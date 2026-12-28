#!/bin/sh
# Times the screen code on the emulated board. Needs ESP-IDF's export.sh and qemu-xtensa.
# usage: run.sh BUILD_DIR
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?build directory}
mkdir -p "$out"
out=$(cd "$out" && pwd)
idf.py -C "$here" -B "$out/build" -DSDKCONFIG="$out/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="$here/../../sdkconfig.defaults;$here/sdkconfig.emu" build > "$out/build.log" 2>&1 || { tail -30 "$out/build.log"; exit 1; }
(cd "$out/build" && esptool.py --chip esp32s3 merge_bin --fill-flash-size 4MB -o flash.bin @flash_args > /dev/null)
rm -f "$out/serial.log"
timeout 300 qemu-system-xtensa -nographic -no-reboot -icount shift=2 -machine esp32s3 -m 8M \
    -global driver=ssi_psram,property=is_octal,value=true \
    -drive file="$out/build/flash.bin",if=mtd,format=raw -serial file:"$out/serial.log" -monitor none > /dev/null 2>&1 &
pid=$!
for i in $(seq 300); do
    grep -aq "BENCH done" "$out/serial.log" 2>/dev/null && break
    sleep 1
done
kill $pid 2>/dev/null || true
grep -a "BENCH\|assert\|abort\|Guru" "$out/serial.log"
grep -aq "BENCH done" "$out/serial.log"      # cut short or crashed: a failure
