#include "audio.h"
#include "heap.h"
#include "serial.h"
#include "format.h"

struct Bd {
    u32 address;
    u16 samples;
    u16 flags;
};

static const int BD_COUNT = 8;
static const u32 BUF_BYTES = 4096;
static const u32 SAMPLE_RATE = 44100;
static u16 g_mixer = 0;
static u16 g_nabm = 0;
static u8* g_buffers = nullptr;
static Bd* g_bdl = nullptr;
static char g_name[64];

static u32 pci_read(u8 bus, u8 dev, u8 fn, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    u32 v = ind(0xCFC);
    return (off & 3) ? (v >> ((off & 3) * 8)) : v;
}

static void pci_write(u8 bus, u8 dev, u8 fn, u8 off, u32 value)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outd(0xCF8, addr);
    outd(0xCFC, value);
}

static bool wait_codec_ready(u32 timeout)
{
    for (u32 i = 0; i < timeout; ++i) {
        if (ind((u32)g_nabm + 0x30) & 0x100)   // GLOB_STA.CR
            return true;
        io_wait();
    }
    return false;
}

bool AudioInit()
{
    g_mixer = 0;
    g_nabm = 0;
    for (u8 bus = 0; bus < 4 && !g_nabm; ++bus) {
        for (u8 dev = 0; dev < 32 && !g_nabm; ++dev) {
            u32 id = pci_read(bus, dev, 0, 0);
            if (id == 0xFFFFFFFF || id == 0)
                continue;
            u32 classCode = pci_read(bus, dev, 0, 8) >> 16;
            if (classCode != 0x0401)
                continue;
            u32 vendor = id & 0xFFFF;
            u32 device = id >> 16;
            format(g_name, sizeof(g_name), "AC97 %04X:%04X bus%u dev%u",
                   (u32)vendor, (u32)device, (u32)bus, (u32)dev);

            pci_write(bus, dev, 0, 4, pci_read(bus, dev, 0, 4) | 0x5);
            u32 bar0 = pci_read(bus, dev, 0, 0x10);
            u32 bar1 = pci_read(bus, dev, 0, 0x14);
            g_mixer = (u16)(bar0 & ~1u);
            g_nabm = (u16)(bar1 & ~1u);
        }
    }
    if (!g_mixer || !g_nabm) {
        serial_printf("Audio: no AC97 card found\n");
        return false;
    }

    outd((u32)g_nabm + 0x2C, 0x2);      // cold reset -> operational, no IRQ
    bool ready = wait_codec_ready(20000);
    outw(g_mixer + 0x00, 0xFFFF);       // reset codec registers
    ready = wait_codec_ready(20000) || ready;
    outw(g_mixer + 0x02, 0x0000);       // master volume max
    outw(g_mixer + 0x04, 0x0000);       // aux/headphone volume max
    outw(g_mixer + 0x18, 0x0000);       // PCM output volume max
    outw(g_mixer + 0x26, 0x0000);       // power up ADC/DAC/mixer/output
    outw(g_mixer + 0x2C, SAMPLE_RATE);  // DAC sample rate
    outw(g_nabm + 0x16, 0x1F);          // clear transfer status

    g_bdl = (Bd*)kmalloc_aligned(sizeof(Bd) * BD_COUNT, 256);
    g_buffers = (u8*)kmalloc_aligned(BUF_BYTES * BD_COUNT, 256);
    if (!g_bdl || !g_buffers) {
        serial_printf("Audio: descriptor/buffer allocation failed\n");
        g_nabm = 0;
        return false;
    }
    memset(g_bdl, 0, sizeof(Bd) * BD_COUNT);
    for (int i = 0; i < BD_COUNT; ++i) {
        g_bdl[i].address = (u32)(usize)(g_buffers + i * BUF_BYTES);
        g_bdl[i].samples = BUF_BYTES / 2;
        g_bdl[i].flags = 0;
    }
    serial_printf("Audio: %s mixer=%x nabm=%x bdl=%p codec=%s\n", g_name,
                  (u32)g_mixer, (u32)g_nabm, (usize)g_bdl, ready ? "ready" : "timeout");
    serial_printf("Audio: master=%x pcm=%x rate=%x extid=%x pwr=%x extstat=%x gsta=%x\n",
                  (u32)inw(g_mixer + 0x02), (u32)inw(g_mixer + 0x18),
                  (u32)inw(g_mixer + 0x2C), (u32)inw(g_mixer + 0x28),
                  (u32)inw(g_mixer + 0x26), (u32)inw(g_mixer + 0x2A),
                  ind((u32)g_nabm + 0x30));
    return true;
}

bool AudioReady() { return g_nabm != 0; }
const char* AudioDeviceName() { return g_name; }

// Triangle wave, one cycle = 65536 phase units. Taking the low 16 bits of the
// accumulator gives the position *within* a cycle; the high bits are just the
// cycle count and must not be used to shape the wave.
static u16 tone_sample(u64 index, u32 freq)
{
    u64 acc = index * (u64)freq * 65536ULL / SAMPLE_RATE;
    u32 frac = (u32)acc & 0xFFFF;
    int tri = (frac < 0x8000) ? (int)frac : 0xFFFF - (int)frac;   // 0..32767
    return (u16)(short)(tri - 16384);                             // +/-16384
}

static void fill_tone(u32 freq, u32 phaseOffset)
{
    if (!g_buffers)
        return;
    u32 totalWords = (BUF_BYTES * BD_COUNT) / 2;
    u16* p = (u16*)g_buffers;
    // AC'97 PCM-out is stereo: each 16-bit word is one channel, so a frame is
    // a (left, right) pair. Advance the tone once per frame, not per word.
    for (u32 f = 0; f < totalWords / 2; ++f) {
        u16 s = tone_sample((u64)f + phaseOffset, freq);
        p[f * 2 + 0] = s;
        p[f * 2 + 1] = s;
    }
}

void AudioBeep(u32 frequency, u32 durationMs)
{
    if (!AudioReady())
        return;
    if (frequency < 40)
        frequency = 40;
    if (frequency > 12000)
        frequency = 12000;
    // Samples are stereo frames: one 16-bit word per channel.
    u32 maxFrames = (BUF_BYTES * BD_COUNT) / 4;
    u32 frames = (SAMPLE_RATE * durationMs) / 1000;
    if (frames > maxFrames)
        frames = maxFrames;
    if (frames < 128)
        frames = 128;
    u32 words = frames * 2;

    u64 flags = irq_save();
    outb(g_nabm + 0x1B, 0x00);          // stop bus master
    outb(g_nabm + 0x1B, 0x02);          // reset PCM-out box
    for (volatile int i = 0; i < 1000; ++i)
        io_wait();
    outb(g_nabm + 0x1B, 0x00);          // release reset

    fill_tone(frequency, 0);

    // Chain only the descriptors we actually filled; the last one gets the
    // buffer-underrun policy bit so the engine halts cleanly at the end.
    u32 remaining = words;
    int used = 0;
    for (int i = 0; i < BD_COUNT && remaining; ++i) {
        u32 chunk = remaining > (BUF_BYTES / 2) ? (BUF_BYTES / 2) : remaining;
        g_bdl[i].samples = (u16)chunk;
        g_bdl[i].flags = 0;
        remaining -= chunk;
        used = i + 1;
    }
    if (used)
        g_bdl[used - 1].flags = 0x4000;

    outd((u32)g_nabm + 0x10, (u32)(usize)g_bdl);
    outb(g_nabm + 0x15, (u8)(used - 1));
    outw(g_nabm + 0x16, 0x1F);          // clear all PO status bits
    outb(g_nabm + 0x1B, 0x01);          // start DMA

    serial_printf("Beep: %u Hz %u ms words=%u used=%d b0=%x/%u tone=%x,%x,%x\n",
                  frequency, durationMs, words, used,
                  g_bdl[0].address, g_bdl[0].samples,
                  ((u16*)g_buffers)[0], ((u16*)g_buffers)[1], ((u16*)g_buffers)[100]);
    for (volatile int i = 0; i < 20000; ++i)
        io_wait();
    serial_printf("Beep: SR=%x CIV=%u PICB=%u CR=%x\n",
                  (u32)inw(g_nabm + 0x16), (u32)inb(g_nabm + 0x14),
                  (u32)inw(g_nabm + 0x18), (u32)inb(g_nabm + 0x1B));
    for (volatile int i = 0; i < 200000; ++i)
        io_wait();
    serial_printf("Beep: later SR=%x CIV=%u PICB=%u CR=%x\n",
                  (u32)inw(g_nabm + 0x16), (u32)inb(g_nabm + 0x14),
                  (u32)inw(g_nabm + 0x18), (u32)inb(g_nabm + 0x1B));
    irq_restore(flags);
}

u32 AudioSampleRate() { return SAMPLE_RATE; }

void AudioStop()
{
    if (!AudioReady())
        return;
    outb(g_nabm + 0x1B, 0x00);          // stop bus-master DMA
    outb(g_nabm + 0x1B, 0x02);          // reset PCM-out
    for (volatile int i = 0; i < 256; ++i)
        io_wait();
    outb(g_nabm + 0x1B, 0x00);          // release reset
}

// Resample one frame index from `rate` to 44100 using linear interpolation.
static i16 pcm_resample(const i16* src, u32 frameCount, u32 rate, u32 outIndex, u32 channel)
{
    u64 pos = (u64)outIndex * rate / SAMPLE_RATE;
    u32 i = (u32)pos;
    if (i >= frameCount)
        return 0;
    u32 next = i + 1 < frameCount ? i + 1 : i;
    i32 a = src[i * 2 + channel];
    i32 b = src[next * 2 + channel];
    u32 frac = (u32)((pos - i) * 65536ull);
    i32 v = a + (int)(((b - a) * (i32)frac) >> 16);
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    return (i16)v;
}

// Push up to 8 buffers through the AC'97 PCM-out DMA and wait for the last
// descriptor to be consumed.  No IRQ is needed: CIV is polled.
static bool pcm_play_chunk(const i16* frames, u32 count)
{
    u32 words = count * 2;
    if (!words || words > (BUF_BYTES * BD_COUNT) / 2)
        return false;

    u64 flags = irq_save();
    AudioStop();
    u32 remaining = words;
    u32 written = 0;
    int used = 0;
    for (int i = 0; i < BD_COUNT && remaining; ++i) {
        u32 chunk = remaining > (BUF_BYTES / 2) ? (BUF_BYTES / 2) : remaining;
        u16* dst = (u16*)g_buffers + (usize)i * (BUF_BYTES / 2);
        for (u32 w = 0; w < chunk; ++w)
            dst[w] = (u16)frames[written + w];
        g_bdl[i].address = (u32)(usize)dst;
        g_bdl[i].samples = (u16)chunk;
        g_bdl[i].flags = 0;
        written += chunk;
        remaining -= chunk;
        used = i + 1;
    }
    if (used)
        g_bdl[used - 1].flags = 0x4000;      // EOL: halt after the last buffer

    outd((u32)g_nabm + 0x10, (u32)(usize)g_bdl);
    outb(g_nabm + 0x15, (u8)(used - 1));
    outw(g_nabm + 0x16, 0x1F);
    outb(g_nabm + 0x1B, 0x01);

    u32 last = (u32)(used - 1);
    for (volatile u32 spin = 0; spin < 8000000u; ++spin) {
        u32 civ = inb(g_nabm + 0x14);
        if (civ >= last)
            break;
        io_wait();
    }
    for (volatile int i = 0; i < 512; ++i)
        io_wait();
    AudioStop();
    irq_restore(flags);
    return true;
}

bool AudioPlayPcm(const i16* frames, u32 frameCount, u32 sampleRate)
{
    if (!AudioReady() || !frames || !frameCount || !sampleRate)
        return false;
    u64 total = (u64)frameCount * SAMPLE_RATE / sampleRate;
    if (!total)
        return false;
    const u32 maxFrames = (BUF_BYTES * BD_COUNT) / 4;   // 8192 stereo frames

    i16* resampled = (i16*)kmalloc(sizeof(i16) * 2 * maxFrames, 16);
    if (!resampled)
        return false;
    for (u64 at = 0; at < total; at += maxFrames) {
        u32 chunk = (u32)(total - at < maxFrames ? total - at : maxFrames);
        for (u32 f = 0; f < chunk; ++f) {
            resampled[f * 2 + 0] =
                pcm_resample(frames, frameCount, sampleRate, (u32)(at + f), 0);
            resampled[f * 2 + 1] =
                pcm_resample(frames, frameCount, sampleRate, (u32)(at + f), 1);
        }
        if (!pcm_play_chunk(resampled, chunk)) {
            kfree(resampled);
            return false;
        }
    }
    kfree(resampled);
    return true;
}

void AudioChime()
{
    if (!AudioReady())
        return;
    // Four ascending notes, one per descriptor pair.
    u64 flags = irq_save();
    serial_printf("AudioChime: reset\n");
    outb(g_nabm + 0x1B, 0x01);
    outb(g_nabm + 0x1B, 0x02);
    for (volatile int i = 0; i < 1000; ++i)
        io_wait();
    serial_printf("AudioChime: fill\n");

    static const u32 notes[4] = { 523, 659, 784, 1047 };
    u16* p = (u16*)g_buffers;
    for (int b = 0; b < BD_COUNT; ++b) {
        u32 freq = notes[(b / 2) & 3];
        for (u32 f = 0; f < BUF_BYTES / 4; ++f) {
            u16 s = tone_sample(f, freq);
            p[b * (BUF_BYTES / 2) + f * 2 + 0] = s;
            p[b * (BUF_BYTES / 2) + f * 2 + 1] = s;
        }
        g_bdl[b].samples = BUF_BYTES / 2;
        g_bdl[b].flags = (u16)(b == BD_COUNT - 1 ? 0x4000 : 0);
    }
    serial_printf("AudioChime: start dma\n");
    outd((u32)g_nabm + 0x10, (u32)(usize)g_bdl);
    outb(g_nabm + 0x15, (u8)(BD_COUNT - 1));
    outw(g_nabm + 0x16, 0x1C);
    outb(g_nabm + 0x1B, 0x01);
    irq_restore(flags);
    serial_printf("AudioChime: done\n");
}
