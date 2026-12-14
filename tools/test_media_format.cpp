// Host-side regression test for kernel/media_format.h.
// Build: clang++ -std=c++20 -I kernel tools/test_media_format.cpp -o /tmp/test_media_format
#include "media_format.h"

#include <cassert>
#include <cstdio>
#include <vector>

static void make_wav(std::vector<u8>& out, u16 channels, u16 bits, u32 rate,
                     const std::vector<u8>& samples)
{
    out.resize(44 + samples.size(), 0);
    memcpy(out.data(), "RIFF", 4);
    media_put32(out.data() + 4, 36 + (u32)samples.size());
    memcpy(out.data() + 8, "WAVEfmt ", 8);
    media_put32(out.data() + 16, 16);
    media_put16(out.data() + 20, 1);
    media_put16(out.data() + 22, channels);
    media_put32(out.data() + 24, rate);
    media_put32(out.data() + 28, rate * channels * bits / 8);
    media_put16(out.data() + 32, (u16)(channels * bits / 8));
    media_put16(out.data() + 34, bits);
    memcpy(out.data() + 36, "data", 4);
    media_put32(out.data() + 40, (u32)samples.size());
    memcpy(out.data() + 44, samples.data(), samples.size());
}

int main()
{
    // 8000 Hz mono 16-bit: four samples (0, 10000, -10000, 0).
    std::vector<u8> samples;
    const i16 src[4] = { 0, 10000, -10000, 0 };
    for (i16 v : src) {
        u8 b[2];
        media_put16(b, (u16)v);
        samples.push_back(b[0]);
        samples.push_back(b[1]);
    }
    std::vector<u8> wav;
    make_wav(wav, 1, 16, 8000, samples);

    MediaInfo info;
    assert(MediaProbe(wav.data(), (u32)wav.size(), info));
    assert(info.kind == MEDIA_WAV);
    assert(info.channels == 1 && info.bits == 16 && info.sampleRate == 8000);
    assert(info.frames == 4);

    std::vector<i16> pcm(4096);
    u32 frames = 0;
    assert(MediaDecodeAudio(wav.data(), (u32)wav.size(), info,
                            pcm.data(), 4096, &frames));
    assert(frames == 4 * 44100 / 8000);
    assert(pcm[0] == 0);
    assert(pcm[22] != 0);                      // mono duplicated to both channels
    assert(pcm[23] == pcm[22]);

    std::vector<u8> reencoded(44 + frames * 4);
    u32 wavBytes = MediaEncodeWav(pcm.data(), frames, reencoded.data());
    assert(wavBytes == 44 + frames * 4);
    MediaInfo check;
    assert(MediaProbe(reencoded.data(), wavBytes, check));
    assert(check.kind == MEDIA_WAV && check.channels == 2 &&
           check.sampleRate == 44100 && check.frames == frames);

    // 2x2 bottom-up 24bpp BMP: rows are stored blue,green,red.
    std::vector<u8> bmp(54 + 16, 0);
    bmp[0] = 'B'; bmp[1] = 'M';
    media_put32(bmp.data() + 2, (u32)bmp.size());
    media_put32(bmp.data() + 10, 54);
    media_put32(bmp.data() + 14, 40);
    media_put32(bmp.data() + 18, 2);
    media_put32(bmp.data() + 22, 2);
    media_put16(bmp.data() + 26, 1);
    media_put16(bmp.data() + 28, 24);
    media_put32(bmp.data() + 34, 16);
    const u8 pixels[16] = {
        30, 20, 10,  60, 50, 40,  0, 0,
        90, 80, 70, 120, 110, 100, 0, 0,
    };
    memcpy(bmp.data() + 54, pixels, 16);
    MediaInfo img;
    assert(MediaProbe(bmp.data(), (u32)bmp.size(), img));
    assert(img.kind == MEDIA_BMP && img.width == 2 && img.height == 2);
    u32 rgba[4];
    assert(MediaDecodeBmp(bmp.data(), (u32)bmp.size(), img, rgba, 4));
    assert((rgba[0] & 0xFFFFFF) == 0x46505Au);   // bottom-up BMP: top-left pixel
    assert((rgba[3] & 0xFFFFFF) == 0x28323Cu);   // bottom-right pixel

    std::vector<u8> rgb(12);
    for (u32 i = 0; i < 4; ++i) {
        rgb[i * 3 + 0] = (u8)(rgba[i] & 0xFF);
        rgb[i * 3 + 1] = (u8)((rgba[i] >> 8) & 0xFF);
        rgb[i * 3 + 2] = (u8)((rgba[i] >> 16) & 0xFF);
    }
    std::vector<u8> outBmp(54 + 16);
    u32 bmpBytes = MediaEncodeBmp(rgb.data(), 2, 2, outBmp.data());
    assert(bmpBytes == 70);
    MediaInfo roundTrip;
    assert(MediaProbe(outBmp.data(), bmpBytes, roundTrip));
    assert(roundTrip.kind == MEDIA_BMP && roundTrip.width == 2);

    // Raw RGB probe with explicit dimensions.
    MediaInfo raw;
    assert(MediaProbe(rgb.data(), (u32)rgb.size(), raw, 2, 2));
    assert(raw.kind == MEDIA_RGB && raw.frames == 0);

    std::puts("media_format: ALL TESTS PASSED");
    return 0;
}
