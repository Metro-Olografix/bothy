#!/usr/bin/env python3
"""Build a reversible T-Deck Max test image using already-extracted pinned sources.
No network, no device access, no eFuse provisioning. Linux/WSL.
See --help and docs/19-integration.md.
"""
import argparse
import hashlib
import tarfile
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

def require(path):
    if not path.exists():
        raise SystemExit(f"Missing dependency: {path}")
    return path

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deps",type=Path,required=True,help="Directory with fw/, lvgl-8.3.11/, ninja and cmake-4.0.3-linux-x86_64/")
    parser.add_argument("--output",type=Path,required=True,help="New empty/nonexistent build directory")
    parser.add_argument("--python",default=sys.executable,help="Python with IDF and esptool dependencies, including intelhex")
    parser.add_argument("--jobs",type=int,default=4)
    parser.add_argument("--prepare-only",action="store_true")
    parser.add_argument("--panic-diagnostics",action="store_true",help="Private bench build: print panic/backtrace to local serial before reboot. No persistent coredump.")
    parser.add_argument("--ssh-archive","--ssh-footprint-archive",dest="ssh_archive",type=Path,required=True,
        help="Pinned libssh2 1.11.1 tar.gz for the SSH client.")
    args=parser.parse_args()
    root=Path(__file__).resolve().parents[1]
    deps=args.deps.resolve()
    fw=require(deps/"fw")
    lv=require(deps/"lvgl-8.3.11")
    idf=require(fw/"esp-idf-v5.5.6.261115")
    toolchain=require(fw/"xtensa-esp-elf"/"bin")
    cmake=require(deps/"cmake-4.0.3-linux-x86_64"/"bin"/"cmake")
    ninja=require(deps/"ninja")
    out=args.output.resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit("Output must be a NEW empty directory; refusing to overwrite files.")
    out.mkdir(parents=True,exist_ok=True)
    for dirname in ("src","config","partitions","protocol"):
        shutil.copytree(root/dirname,out/dirname)
    shutil.copy2(root/"CMakeLists.txt",out)
    components=out/"components"
    components.mkdir()
    arduino=components/"framework-arduinoespressif32"
    shutil.copytree(require(fw/"esp32-core-3.3.13"),arduino,symlinks=True,ignore=shutil.ignore_patterns("esp32-core-3.3.13"))
    shutil.copytree(require(fw/"littlefs"),components/"littlefs",symlinks=True)
    shutil.copytree(require(fw/"chmorgan__esp-libhelix-mp3"),components/"chmorgan__esp-libhelix-mp3",symlinks=True)
    # Local-only CMake dependency declarations. No modifications to SDK/driver C or C++.
    p=arduino/"CMakeLists.txt"
    s=p.read_text()
    old="REQUIRES ${requires} PRIV_REQUIRES ${priv_requires}"
    new="REQUIRES ${requires} esp_netif esp_wifi PRIV_REQUIRES ${priv_requires} littlefs"
    if old in s:s=s.replace(old,new,1)
    if new not in s:raise SystemExit("Unexpected Arduino component layout")
    define="target_compile_definitions(${COMPONENT_LIB} PUBLIC ARDUINO_USB_CDC_ON_BOOT=1 ARDUINO_USB_MODE=1)"
    if define not in s:s+="\n"+define+"\n"
    p.write_text(s)
    p=out/"src"/"CMakeLists.txt"
    s=p.read_text().replace("PRIV_REQUIRES framework-arduinoespressif32 ","PRIV_REQUIRES framework-arduinoespressif32 bothy_deps littlefs ")
    s+='''
target_include_directories(${COMPONENT_LIB} PRIVATE "$ENV{IDF_PATH}/components/esp_netif/include" "$ENV{IDF_PATH}/components/esp_netif/private_include" "$ENV{IDF_PATH}/components/lwip/include/apps" "$ENV{IDF_PATH}/components/lwip/include")
target_compile_definitions(${COMPONENT_LIB} PRIVATE ARDUINO_USB_CDC_ON_BOOT=1 ARDUINO_USB_MODE=1 BOARD_HAS_PSRAM BOTHY_TDECKMAX=1 BOTHY_AUDIO_DEVICE=1 STORAGE_DEFERRED_IO=1 DEVICE_SERVICE_TASK=1 RS_HANDHELD_FFI_LINKED=1 HANDHELD_RRC_UI_ENABLED=1 DISPLAY_WIDTH=240 DISPLAY_HEIGHT=320 LV_CONF_INCLUDE_SIMPLE=1)
'''
    p.write_text(s)
    libs=components/"bothy_deps";libs.mkdir()
    for name in ("GxEPD2-1.5.5","Adafruit-GFX-Library-1.12.6","Adafruit_BusIO-1.17.3","Adafruit_TCA8418-1.0.2","ArduinoJson-7.4.3"):
        require(fw/name)
    (libs/"CMakeLists.txt").write_text(f'''
set(FW "{fw}")
set(LV "{lv}")
file(GLOB_RECURSE LV_SRC "${{LV}}/src/*.c")
set(GFX_SRC "${{FW}}/GxEPD2-1.5.5/src/GxEPD2_EPD.cpp" "${{FW}}/GxEPD2-1.5.5/src/gdeq/GxEPD2_310_GDEQ031T10.cpp")
file(GLOB ADA_GFX "${{FW}}/Adafruit-GFX-Library-1.12.6/*.cpp")
file(GLOB ADA_BUS "${{FW}}/Adafruit_BusIO-1.17.3/*.cpp")
file(GLOB ADA_KBD "${{FW}}/Adafruit_TCA8418-1.0.2/*.cpp")
idf_component_register(SRCS ${{LV_SRC}} ${{GFX_SRC}} ${{ADA_GFX}} ${{ADA_BUS}} ${{ADA_KBD}}
 INCLUDE_DIRS "${{LV}}" "${{FW}}/GxEPD2-1.5.5/src" "${{FW}}/Adafruit-GFX-Library-1.12.6" "${{FW}}/Adafruit_BusIO-1.17.3" "${{FW}}/Adafruit_TCA8418-1.0.2" "${{FW}}/ArduinoJson-7.4.3/src" "{out}/src/ui"
 REQUIRES framework-arduinoespressif32)
target_compile_definitions(${{COMPONENT_LIB}} PUBLIC LV_CONF_INCLUDE_SIMPLE=1)
''')
    third=out/"third_party";third.mkdir()
    (third/"codec2").symlink_to(require(fw/"codec2-310777b1c6f1af0bc7c72f5b32f80f6fd9136962"),target_is_directory=True)
    (out/"scripts").mkdir()
    shutil.copy2(root/"scripts"/"fetch-codec2.sh",out/"scripts")
    subprocess.run(["bash",str(out/"scripts"/"fetch-codec2.sh"),"--local-source"],check=True)
    (out/"config"/"local.defaults").write_text('''CONFIG_ARDUINO_VARIANT="esp32s3"
CONFIG_ARDUINO_SELECTIVE_COMPILATION=y
CONFIG_ARDUINO_SELECTIVE_FS=y
CONFIG_ARDUINO_SELECTIVE_SD=y
CONFIG_ARDUINO_SELECTIVE_SPI=y
CONFIG_ARDUINO_SELECTIVE_Wire=y
CONFIG_ARDUINO_SELECTIVE_Preferences=y
CONFIG_ARDUINO_SELECTIVE_Network=y
CONFIG_ARDUINO_SELECTIVE_WiFi=y
CONFIG_ARDUINO_SELECTIVE_LittleFS=y
''')
    if args.panic_diagnostics:
        with (out/"config"/"local.defaults").open("a") as f:
            f.write("CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y\n# CONFIG_ESP_SYSTEM_PANIC_SILENT_REBOOT is not set\n")
    env=os.environ.copy()
    env["PATH"]=os.pathsep.join(map(str,[deps,toolchain,cmake.parent,env.get("PATH","")]))
    env["IDF_PATH"]=str(idf)
    env["PYTHONPATH"]=os.pathsep.join(map(str,[fw/"py",fw,env.get("PYTHONPATH","")]))
    env["IDF_COMPONENT_MANAGER"]="0"
    build=out/"build"
    cmd=[str(cmake),"-S",str(out),"-B",str(build),"-G","Ninja",
         "-DIDF_TARGET=esp32s3","-DBOTHY_TARGET=tdeckmax",f"-DEXTRA_COMPONENT_DIRS={out/'src'}",
         f"-DCMAKE_MAKE_PROGRAM={ninja}",f"-DPYTHON={args.python}","-DPYTHON_DEPS_CHECKED=1",
         "-DSDKCONFIG_DEFAULTS=config/sdkconfig.defaults;config/sdkconfig.defaults.release;config/local.defaults"]
    if args.ssh_archive:
        archive=args.ssh_archive.resolve()
        expected="d9ec76cbe34db98eec3539fe2c899d26b0c837cb3eb466a56b0f109cabf658f7"
        if hashlib.sha256(archive.read_bytes()).hexdigest()!=expected:
            raise SystemExit("Unexpected libssh2 archive SHA-256")
        sshdir=out/"third_party"/"ssh-footprint"
        sshdir.mkdir()
        with tarfile.open(archive,mode="r:gz") as t:
            t.extractall(path=sshdir,filter="data")
        cmd.append(f"-DBOTHY_SSH2_PROBE_DIR={sshdir/'libssh2-1.11.1'}")
    subprocess.run(cmd,env=env,check=True)
    if args.prepare_only:return
    subprocess.run([str(cmake),"--build",str(build),"-j",str(args.jobs)],env=env,check=True)
    cfg=(out/"sdkconfig").read_text()
    panic="CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y" if args.panic_diagnostics else "CONFIG_ESP_SYSTEM_PANIC_SILENT_REBOOT=y"
    for feature in ["CONFIG_HEAP_POISONING_LIGHT=y","CONFIG_ESP_TASK_WDT_PANIC=y",panic,"CONFIG_COMPILER_STACK_CHECK_MODE_STRONG=y","# CONFIG_SECURE_BOOT is not set","# CONFIG_SECURE_FLASH_ENC_ENABLED is not set"]:
        if feature not in cfg:raise SystemExit("Unexpected sdkconfig: "+feature)
    flash=json.loads((build/"flasher_args.json").read_text())
    opts=flash["flash_settings"]
    cmd=[args.python,"-m","esptool","--chip","esp32s3","merge-bin","--flash-mode",opts["flash_mode"],"--flash-size",opts["flash_size"],"--flash-freq",opts["flash_freq"],"-o",str(out/"bothy-merged.bin")]
    for address,path in flash["flash_files"].items():cmd.extend([address,str(build/path)])
    subprocess.run(cmd,env=env,check=True)
    print("Merged firmware:",out/"bothy-merged.bin")
if __name__=="__main__":main()
