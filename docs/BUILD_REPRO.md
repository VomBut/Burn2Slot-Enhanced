# BUILD-01 · воспроизводимая сборка B2S 0.3.19

28 декабря 2026 · Linux x86-64, Debian 13. Код ветки b2s/write-controls-019, коммит ed34397d4877a7fe10e6c5abdcbd22cdfd3e4dec. SHA-256 исходного candidate ZIP — 458ce04cdf968a3065637de71a9770f9d42ff1c0b5b473fe03f89cc577085990. В архиве для распространения обновлены только README и эта инструкция.

## Среда

В этой сборке использован официальный образ devkitpro/devkitarm для linux/amd64. Две части SDK проверены по SHA-256 из [BUILD-PROVENANCE.md](BUILD-PROVENANCE.md). Установлены devkitARM r68-1 с GCC 16.1.0, libnds 2.0.2-1, Calico 1.2.0-1, libfat-nds 2.1.0-4, ndstool 2.3.1-1, libgba 0.5.4-1 и gba-tools 1.2.0-1. Используется штатный ARM7 из SDK.

Если SDK отсутствует, в отдельной пустой папке Linux можно извлечь его без Docker и прав администратора. Нужны Python 3, tar, sha256sum и доступ к Docker Hub. Не запускать файлы до проверки хешей. Установленные утилиты хоста — make, g++, Python 3, unzip и стандартные средства GNU.

```sh
set -eu
mkdir -p sdk
python3 - <<'PY'
import hashlib, json, shutil, urllib.request as u
repo = "devkitpro/devkitarm"
manifest = "15b79ce75822c289538d8153da5fa7aafe5e6adc32ad8a575a197beca0f0761b"
layers = ["ea5d3216df1fb580c54c016ee13ff58eb965c0a0b0ef08afd8dfd5a1c03e95a8",
          "3c5026e520aeec9e208399f6d0a62098d5ee4c13d8cca97cdb9adbc6bb56a1c0"]
url = "https://auth.docker.io/token?service=registry.docker.io&scope=repository:"+repo+":pull"
token = json.load(u.urlopen(url, timeout=90))["token"]
def fetch(kind, digest):
    req = u.Request("https://registry-1.docker.io/v2/"+repo+"/"+kind+"/sha256:"+digest)
    req.add_unredirected_header("Authorization", "Bearer "+token)
    req.add_header("Accept","application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json")
    return u.urlopen(req, timeout=120)
with fetch("manifests", manifest) as f:
    raw = f.read()
if hashlib.sha256(raw).hexdigest()!=manifest:
    raise SystemExit("unexpected manifest")
expected = {s["digest"]:s["size"] for s in json.loads(raw)["layers"]}
for i, digest in enumerate(layers):
    size = expected["sha256:"+digest]
    h = hashlib.sha256()
    with fetch("blobs",digest) as src, open("sdk%d.tgz"%i,"xb") as out:
        while True:
            data = src.read(1048576)
            if not data: break
            h.update(data)
            out.write(data)
        if out.tell()!=size or h.hexdigest()!=digest:
            raise SystemExit("invalid SDK layer")
PY
for layer in sdk0.tgz sdk1.tgz
do
  tar -xzf "$layer" --no-same-owner -C sdk opt/devkitpro
done
export DEVKITPRO="$PWD/sdk/opt/devkitpro"
export DEVKITARM="$DEVKITPRO/devkitARM"
export PATH="$DEVKITARM/bin:$DEVKITPRO/tools/bin:$PATH"
export LC_ALL=C
```

## Проверка и две независимые сборки

Из той же папки в том же shell укажите путь к ZIP. Выберите новые пустые каталоги a и b. Скрипт check_ui_syntax.sh выполняет make clean. Не передавайте флаг Python -O, он отключает проверки assert.

```sh
set -eu
src="$PWD/Burn2Slot_Enhanced_v0.3.19_source.zip"
for dir in a b
do
  mkdir "$dir"
  unzip -q "$src" -d "$dir"
done
(
  cd a/Burn2Slot_Enhanced
  sh tests/run_session.sh
  sh tests/run.sh
)
for dir in a b
do
  (
    cd "$dir/Burn2Slot_Enhanced"
    sh tests/check_ui_syntax.sh
    make -C gba_test -j4
    python3 tests/check_artifacts.py Burn2Slot_Enhanced_v0.3.19.nds gba_test/B2SE_SaveTest.gba
    sha256sum Burn2Slot_Enhanced_v0.3.19.nds gba_test/B2SE_SaveTest.gba
  )
done
for name in Burn2Slot_Enhanced_v0.3.19.nds gba_test/B2SE_SaveTest.gba
do
  cmp "a/Burn2Slot_Enhanced/$name" "b/Burn2Slot_Enhanced/$name"
done
(
  cd a/Burn2Slot_Enhanced
  python3 tools/make_stress_rom.py gba_test/B2SE_SaveTest.gba ../Stress8M.gba
  sh tests/run_session.sh "$PWD/../Stress8M.gba"
)
```

## Контрольные результаты

- NDS — 421 888 Б, SHA-256 46e14ef04355f5c62c24f77e2468f7dda16f870a27a550a026c78822352e2775.
- GBA-тест — 56 584 Б, SHA-256 11717e2c049d1b7a88c01bfd28001952c9cc6be770d717eeef657536b02f91e4.
- Сравнение обоих файлов в двух сборках побайтное. ARM9 324 768 Б с 0x4000, ARM7 45 940 Б с 0x53600. Проверены границы, CRC заголовка и логотипа, DLDI в ARM9 по 0x4D58, версия в баннере. DLDI — место под драйвер загрузчика. Реальный доступ к карте требует проверки на приставке.
- HOST — 198 137 проверок ядра, 42 сценария выбора, 128 комбинаций меню. Полная регрессия и отдельный синтетический ROM 8 МиБ CRC32 A0BB36AB прошли. 193 стирания относятся к FakeBus.
- При расхождении проверить исходники и версии пакетов, сравнить первый отличающийся байт через cmp и определить, в каком разделе он находится. Не помечать несовпадающие сборки воспроизводимыми.
- На DS эта версия ещё не испытана. [Безопасная проверка чтения и отчётов](V0319.md). Настоящие испытания записи требуют отдельного согласования и резервных копий.
