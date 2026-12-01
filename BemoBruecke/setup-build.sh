#!/usr/bin/env bash
# ---------------------------------------------------------------------------
#  Build-Umgebung fuer die BEMO-Bruecke aufsetzen und bauen (Linux oder macOS).
#  Ergebnis: build/bemo-bruecke.bin (App, Offset 0x20000) und build/bemo-bruecke-full.bin (Offset 0x0)
#
#  Standardweg mit Internet: ESP-IDF und esp-matter nach Anleitung installieren
#  (https://docs.espressif.com/projects/esp-matter/en/latest/esp32/developing.html),
#  dann nur Schritt 4 und 5. Die Schritte 1-3 sind der Weg ohne Zugriff auf
#  components.espressif.com und die CIPD-Server von Google (so wurde die Firmware gebaut).
# ---------------------------------------------------------------------------
set -euo pipefail
ROOT=${ESP_ROOT:-$HOME/esp}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$ROOT" && cd "$ROOT"

# 1. Quellen
[ -d esp-idf ]    || git clone --depth 1 -b v5.4.1 --recurse-submodules --shallow-submodules https://github.com/espressif/esp-idf.git
[ -d esp-matter ] || {
  git clone --depth 1 -b release/v1.4.2 https://github.com/espressif/esp-matter.git
  (cd esp-matter && git submodule update --init --depth 1 connectedhomeip/connectedhomeip &&
   cd connectedhomeip/connectedhomeip && ./scripts/checkout_submodules.py --platform esp32 linux --shallow)
}
(cd esp-idf && ./install.sh esp32s3 || python3 tools/idf_tools.py install-python-env --no-constraints)

# 2. gn in der Version, die Pigweed erwartet, und eine leere Pigweed-Umgebung
if [ ! -x gn-src/out/gn ]; then
  git clone https://github.com/timniederhausen/gn.git gn-src
  (cd gn-src && git checkout 487f8353f15456474437df32bb186187b0940b45 && python3 build/gen.py --no-last-commit-position &&
   printf '#define LAST_COMMIT_POSITION_NUM 2200\n#define LAST_COMMIT_POSITION "2200 (487f8353f154)"\n' > out/last_commit_position.h &&
   ninja -C out gn)
fi
CHIP=esp-matter/connectedhomeip/connectedhomeip
[ -f $CHIP/build_overrides/pigweed_environment.gni ] || cat > $CHIP/build_overrides/pigweed_environment.gni <<'GNI'
declare_args() {
  pw_env_setup_CIPD_PIGWEED = ""
  pw_env_setup_CIPD_PYTHON = ""
  pw_env_setup_VIRTUAL_ENV = ""
  pw_env_setup_PACKAGE_ROOT = ""
}
GNI

# 3. Komponenten, die sonst der Component Manager holt, direkt ins Projekt
mkdir -p vendor && cd vendor
[ -d esp-protocols ]       || git clone --depth 1 https://github.com/espressif/esp-protocols.git
[ -d esp_secure_cert_mgr ] || git clone --depth 1 https://github.com/espressif/esp_secure_cert_mgr.git
[ -d json_parser ]         || git clone --depth 1 https://github.com/espressif/json_parser.git
[ -d json_generator ]      || git clone --depth 1 https://github.com/espressif/json_generator.git
[ -d jsmn ]                || git clone --depth 1 https://github.com/zserge/jsmn.git
cd "$HERE" && mkdir -p components && cd components
V=$ROOT/vendor
[ -d mdns ] || cp -r $V/esp-protocols/components/mdns mdns
[ -d esp_secure_cert_mgr ] || { cp -r $V/esp_secure_cert_mgr esp_secure_cert_mgr; rm -rf esp_secure_cert_mgr/{examples,test_apps,docs}; }
if [ ! -d json_parser ]; then
  mkdir -p json_parser/jsmn && cp -r $V/json_parser/{src,include,LICENSE} json_parser/ && cp $V/jsmn/jsmn.h json_parser/jsmn/
  echo 'idf_component_register(SRCS "src/json_parser.c" INCLUDE_DIRS "include" ".")' > json_parser/CMakeLists.txt
fi
if [ ! -d json_generator ]; then
  mkdir -p json_generator && cp $V/json_generator/json_generator.{c,h} json_generator/
  echo 'idf_component_register(SRCS "json_generator.c" INCLUDE_DIRS ".")' > json_generator/CMakeLists.txt
fi
# zwei kleine Anpassungen an esp-matter, damit es ohne Component Manager baut
EM=$ROOT/esp-matter/components
sed -i.bak 's/set(requires_list chip esp_matter esp_matter_console spiffs esp_http_client)$/set(requires_list chip esp_matter esp_matter_console spiffs esp_http_client json_parser json_generator)/' $EM/esp_matter_controller/CMakeLists.txt
sed -i.bak 's/^if ("${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" VERSION_GREATER_EQUAL "5.0")/if (CONFIG_OPENTHREAD_BORDER_ROUTER AND "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" VERSION_GREATER_EQUAL "5.0")/' $EM/esp_matter_console/CMakeLists.txt

# 4. Umgebung
export IDF_PATH=$ROOT/esp-idf ESP_MATTER_PATH=$ROOT/esp-matter IDF_COMPONENT_MANAGER=0
. $IDF_PATH/export.sh
export PATH=$ROOT/gn-src/out:$PATH
python -m pip install -q lark==1.1.2 stringcase==1.2.0 jinja2==3.1.6

# 5. Bauen
cd "$HERE"
[ -f sdkconfig ] || idf.py set-target esp32s3
idf.py build
cd build && python -m esptool --chip esp32s3 merge_bin -o bemo-bruecke-full.bin --flash_mode dio --flash_freq 80m \
  --flash_size 4MB 0x0 bootloader/bootloader.bin 0x8000 partition_table/partition-table.bin \
  0x1d000 ota_data_initial.bin 0x20000 bemo-bruecke.bin
echo "Fertig: $HERE/build/bemo-bruecke.bin (0x20000) und bemo-bruecke-full.bin (0x0)"
