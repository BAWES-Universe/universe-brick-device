#!/bin/sh
# Wrong clock and expired certificates, on the emulated board with the product's settings.
# Needs ESP-IDF's export.sh, "idf_tools.py install qemu-xtensa" and Python's cryptography.
# usage: run.sh BUILD_DIR [off]      (off: without the date check, to see what it changes)
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?build directory}
mkdir -p "$out/certs"
out=$(cd "$out" && pwd)          # CMake would read a relative one from the project's folder
python3 -I "$here/make_certs.py" "$out/certs"
(cd "$out/certs" && python "$IDF_PATH/components/mbedtls/esp_crt_bundle/gen_crt_bundle.py" --input root.pem -q && mv x509_crt_bundle test_bundle)
defaults="$here/../../sdkconfig.defaults;$here/sdkconfig.emu"
if [ "$2" = off ]; then
    echo "# CONFIG_MBEDTLS_HAVE_TIME_DATE is not set" > "$out/off.cfg"
    echo "CONFIG_MBEDTLS_HAVE_TIME_DATE=n" >> "$out/off.cfg"
    defaults="$defaults;$out/off.cfg"
fi
idf.py -C "$here" -B "$out/build" -DCERTS_DIR="$out/certs" -DSDKCONFIG="$out/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="$defaults" set-target esp32s3 build > "$out/build.log" 2>&1 || { tail -30 "$out/build.log"; exit 1; }
(cd "$out/build" && esptool.py --chip esp32s3 merge_bin --fill-flash-size 4MB -o flash.bin @flash_args > /dev/null)
rm -f "$out/serial.log"
timeout 120 qemu-system-xtensa -nographic -no-reboot -machine esp32s3 \
    -drive file="$out/build/flash.bin",if=mtd,format=raw -serial file:"$out/serial.log" -monitor none > /dev/null 2>&1 &
pid=$!
for i in $(seq 120); do
    grep -q "TLSDATES done" "$out/serial.log" 2>/dev/null && break
    sleep 1
done
kill $pid 2>/dev/null || true
grep -a "TLSDATES" "$out/serial.log"
grep -aq "TLSDATES done, 0 failed" "$out/serial.log"
