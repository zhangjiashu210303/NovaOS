#!/usr/bin/env bash
# Verify NovaOS native VirtIO-GPU driver under Linux QEMU + OVMF.
# Boots with a virtio-gpu-pci primary display, captures the serial log, and
# reports the GPU bring-up lines produced by VirtioGpuInit / eframe-free 2D path.
#
# Usage:  bash tools/verify_gpu_linux.sh [virtio|stdvga] [timeout_sec]
set -o pipefail
cd "$(dirname "$0")/.." || exit 1

GPU=${1:-virtio}
SECS=${2:-25}
QEMU=qemu-system-x86_64
CODE=/usr/share/OVMF/OVMF_CODE_4M.fd
VARS=/usr/share/OVMF/OVMF_VARS_4M.fd
SERIAL=build/gpu_serial.log
VARS_COPY=build/ovmf-vars.fd
SHOT=build/gpu_${GPU}.ppm

mkdir -p build
cp -f "$VARS" "$VARS_COPY"
rm -f "$SERIAL" "$SHOT"

ARGS=(
  -machine pc -m 512M -smp 1 -display none -no-reboot -nographic
  -drive "if=pflash,format=raw,unit=0,readonly=on,file=$CODE"
  -drive "if=pflash,format=raw,unit=1,file=$VARS_COPY"
  -drive "file=fat:rw:esp,format=raw,if=ide,index=0"
  -serial "file:$SERIAL"
  -monitor none
)
if [ "$GPU" = "virtio" ]; then
  ARGS+=(-vga none -device virtio-gpu-pci,xres=1280,yres=800)
else
  ARGS+=(-vga std)
fi

echo "[gpu-verify] booting ($GPU, ${SECS}s) ..."
timeout "${SECS}s" "$QEMU" "${ARGS[@]}" >/dev/null 2>&1
RC=$?
echo "[gpu-verify] qemu exit=$RC (124=timeout is expected)"

if [ ! -f "$SERIAL" ]; then
  echo "[gpu-verify] NO SERIAL LOG — firmware did not reach the serial port"
  exit 2
fi

echo "----- GPU-related serial lines -----"
grep -iE "VirtIO|virtio|GPU:|gpu|display|scanout|resource|EDID|cursor|feature" "$SERIAL" | head -80
echo "------------------------------------"
echo "[gpu-verify] full log: $SERIAL"
