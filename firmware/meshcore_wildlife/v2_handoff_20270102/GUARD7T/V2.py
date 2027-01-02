"""Private GUARD6 overlay builder and explicit, device-specific USB update.
No port is opened by build, stage or check.  Never publish the staged project,
firmware, credentials, backup, or serial receipts.
"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys, time
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
BAT = Path.home()/"Documents"/"Bat"
ARCHIVE = BAT/"Firmware/GUARD6/20261119T042916Z"
SOURCE = ARCHIVE/"Source"
CACHE = Path.home()/"Documents/ChatGPT/Bat Monitor/V2-next-shadow"
ENV = "NZRT_Xiao_S3_WIO_wildlife_repeater"
PRIVATE = Path("C:/workspace/V2-G7T")
BEFORE = "NZRT-J6-GUARD-6"
AFTER = "NZRT-J6-GUARD-7T"
APP = 0x10000
APP_BYTES = 3342336
ORIGINAL = ARCHIVE/"Build/firmware.bin"
SHA = "4e6a4d6ab9425dbf9d51953b05d3d302a858a77cb11a002ea42f6d18fffe3c79"
STAMP = lambda: datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")

def require(ok, message):
    if not ok:
        raise RuntimeError(message)

def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def check(p, expected):
    require(p.is_file() and digest(p)==expected.lower(), "File missing or changed  "+str(p))

def check_base():
    evidence = ARCHIVE/"Validation/upload/candidate.json"
    check(evidence,"7434178399e054311f32a650bb8dca0a560344f73947840f15ccc17b63c54ea2")
    check(ORIGINAL,SHA)
    check(ARCHIVE/"DEPLOYMENT_REPORT.txt","380c8c50ae184d591b90373702453c55051bd633dc84ea0a9af070bc6b37f4c5")
    record=json.loads(evidence.read_text())
    require(record["image_sha256"]==SHA, "GUARD6 archive identity mismatch")
    for group in ("sources","configuration"):
        for name,h in record[group].items():
            check(SOURCE/name,h)
    for name,h in json.loads((HERE/"base-files.json").read_text()).items():
        check(SOURCE/name,h)
    for name,h in json.loads((HERE/"overlay-files.json").read_text()).items():
        check(HERE/"overlay"/name,h)
    report=(ARCHIVE/"DEPLOYMENT_REPORT.txt").read_text()
    return re.search(r"USB serial ([0-9A-Fa-f:]{17})",report).group(1).lower()

def apply_overlay(project):
    for name,h in json.loads((HERE/"overlay-files.json").read_text()).items():
        target=project/name
        require(project.resolve() in target.resolve().parents, "Invalid path")
        target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(HERE/"overlay"/name,target)
        check(target,h)
    for name in ("nzrt/WildlifeDetector.cpp","nzrt/WildlifeUploadConfig.h",
                 "nzrt/WildlifeDetector.h","platformio.local.ini","platformio.ini"):
        check(project/name,digest(SOURCE/name))

def stage():
    check_base()
    deps=CACHE/"build-project/.pio/libdeps"/ENV
    require((deps/"integrity.dat").is_file() and (CACHE/"pio-core/platforms/espressif32/platform.json").is_file(),
            "Missing local V2-next-shadow PlatformIO cache")
    root=PRIVATE/STAMP()
    root.mkdir(parents=True,exist_ok=False)
    print("Private build directory",root,flush=True)
    project=root/"project"
    ignore=shutil.ignore_patterns(".git","__pycache__")
    shutil.copytree(SOURCE,project,ignore=ignore)
    apply_overlay(project)
    # Preserve the pinned RadioLib checkout metadata. Without it PlatformIO
    # tries to install that dependency again from the network.
    shutil.copytree(deps,project/".pio/libdeps"/ENV)
    print("GUARD6 verified.  Overlay prepared.  Detector and receiver settings unchanged.")
    return root

def build():
    root=stage()
    env=os.environ.copy()
    env.update(PLATFORMIO_CORE_DIR=str(CACHE/"pio-core"),PLATFORMIO_SETTING_ENABLE_TELEMETRY="no",
               PLATFORMIO_SETTING_CHECK_PLATFORMIO_INTERVAL="0",PLATFORMIO_SETTING_CHECK_PLATFORMS_INTERVAL="0",
               PLATFORMIO_SETTING_CHECK_LIBRARIES_INTERVAL="0",PLATFORMIO_NO_ANSI="1",PYTHONDONTWRITEBYTECODE="1")
    print("Building the XIAO ESP32-S3 firmware using local PlatformIO dependencies.",flush=True)
    cmd=[sys.executable,"-B","-m","platformio","run","-e",ENV,"-j","4"]
    log=root/"build.log"
    with log.open("wb") as out:
        proc=subprocess.run(cmd,cwd=root/"project",env=env,stdout=out,stderr=subprocess.STDOUT)
    require(proc.returncode==0,"Build failed.  No upload.  Check the private log  "+str(log))
    folder=root/"project/.pio/build"/ENV
    image=folder/"firmware.bin"
    data=image.read_bytes()
    require(data[:1]==b"\xe9" and AFTER.encode() in data and b"G7T1" in data and len(data)<=APP_BYTES,
            "Unexpected image, version or size")
    check(folder/"partitions.bin",digest(ARCHIVE/"Build/partitions.bin"))
    receipt=dict(build=AFTER,image_sha256=digest(image),size=len(data),source=SHA,
                 overlay=digest(HERE/"overlay-files.json"),hardware_verified=False)
    (root/"build.json").write_text(json.dumps(receipt,indent=2))
    print("Build passed.  No device accessed.\nPrivate firmware",image,"\nSHA-256",digest(image))
    return root

def device(usb,seconds=0):
    from serial.tools.list_ports import comports
    end=time.monotonic()+seconds
    while True:
        matches=[x.device for x in comports() if (x.serial_number or "").lower()==usb]
        if len(matches)==1:return matches[0]
        if len(matches)>1 or time.monotonic()>=end:
            raise RuntimeError("The archived V2 USB identity was not found uniquely.  No alternate port will be used.")
        time.sleep(1)

def inspect(usb,expected,folder):
    import serial
    helpers=BAT/"Firmware/GUARD4_Tools"
    check(helpers/"serial_link.py","d6e75bec4b17f0d66f41279cd3db109a48c2270289277ac201f5f84437430884")
    sys.path.insert(0,str(helpers))
    from serial_link import Link,identify,fields
    port=device(usb,25)
    with (folder/(expected+".txt")).open("x",encoding="utf-8") as log, serial.Serial(
            port=None,baudrate=115200,timeout=.25,write_timeout=3) as ser:
        ser.dtr=False
        ser.rts=False
        ser.port=port
        ser.open()
        time.sleep(2)
        link=Link(ser,log)
        identity=identify(link,expected)
        link.session=identity["session"].lower()
        need=["GUARD","WORK","FIRST_PASS","ML_STATUS","DIAG"]
        if expected==AFTER:need.append("TIERS")
        link.send("nzrt status")
        results={}
        end=time.monotonic()+35
        while len(results)<len(need):
            line=link.line(end)
            for key in need:
                if line.startswith("NZRT "+key+" "):results[key]=fields(line)
    require(results["GUARD"]["safe"]=="0" and results["GUARD"]["fault"]=="0","Check GUARD recovery status")
    require(results["FIRST_PASS"]["requested_active"]=="evolved" and results["FIRST_PASS"]["requested_assist"]=="1",
            "Unexpected detector settings")
    require(results["ML_STATUS"]["enabled"]=="1" and results["WORK"]["wav"]=="1","WAV delivery or buffers disabled")
    if expected==AFTER:
        require(results["TIERS"]["available"]=="1" and results["TIERS"]["mode"]=="selective","Check nzrt tiers status")
    return results

def backup_ok(data,expected):
    require(len(data)==8388608,"Expected the complete 8 MiB image")
    require(data[APP:APP+len(expected)]==expected,"Running application differs from the saved receipt")
    part=(ARCHIVE/"Build/partitions.bin").read_bytes()
    require(data[0x8000:0x8000+len(part)]==part,"Flash partition layout mismatch")

def change(restore=False):
    usb=check_base()
    require(re.fullmatch(r"[0-9a-f:]{17}",usb),"USB receipt invalid")
    name=(PRIVATE/"current.txt").read_text().strip()
    require(re.fullmatch(r"\d{8}T\d{12}Z",name),"Invalid build reference")
    root=PRIVATE/name
    receipt=json.loads((root/"build.json").read_text())
    image=root/"project/.pio/build"/ENV/"firmware.bin"
    check(image,receipt["image_sha256"])
    require(receipt["overlay"]==digest(HERE/"overlay-files.json") and receipt["build"]==AFTER,
            "Run Build-V2.cmd from this release first")
    current,target,old,new=(AFTER,BEFORE,image,ORIGINAL) if restore else (BEFORE,AFTER,ORIGINAL,image)
    out=root/STAMP()
    out.mkdir()
    print("Checking V2 and preserving its current flash in",out,flush=True)
    status=inspect(usb,current,out)
    require(status["WORK"]["idle"]=="1" and status["WORK"]["bench"]=="0" and
            status["WORK"]["load"]=="0" and status["DIAG"]["day_mode"]=="STANDBY",
            "Use daytime standby with the queue drained and tests stopped")
    def tool(action,*args):
        port=device(usb,30)
        cmd=[sys.executable,"-B","-m","esptool","--chip","esp32s3","--port",port,
             "--baud","460800",action,*map(str,args)]
        log=out/(action+".log")
        with log.open("xb") as output:
            result=subprocess.run(cmd,stdout=output,stderr=subprocess.STDOUT)
        require(result.returncode==0,"Check "+str(log))
    backup=out/"flash-before.bin"
    tool("read-flash","0","0x800000",backup)
    backup_ok(backup.read_bytes(),old.read_bytes())
    record=dict(backup=digest(backup),old=digest(old),new=digest(new),expected=target,verified=False)
    note=out/"transition.json"
    note.write_text(json.dumps(record,indent=2))
    print("Backup verified.  The next step writes only the V2 application at 0x10000.")
    require(input("Type "+target+" to install it or press Enter to stop  ").strip()==target,"Cancelled before writing")
    check(new,record["new"])
    check(backup,record["backup"])
    tool("write-flash","0x10000",new)
    tool("verify-flash","0x10000",new)
    inspect(usb,target,out)
    record["verified"]=True
    note.write_text(json.dumps(record,indent=2))
    print("Application readback and startup settings verified.  Bench audio and radio tests remain.")

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("action",choices=["check","stage","build","install","restore"])
    action=ap.parse_args().action
    if action=="check":
        check_base()
        print("Verified GUARD6 archive, detector, deployment receipt and overlay.  No USB activity.")
    elif action=="stage":stage()
    elif action=="build":
        root=build()
        index=PRIVATE/("verified-"+root.name+".txt")
        index.write_text(root.name)
        index.replace(PRIVATE/"current.txt")
    else:change(action=="restore")

if __name__=="__main__":
    try:main()
    except (Exception,KeyboardInterrupt) as exc:
        print("STOPPED",exc)
        raise SystemExit(1)
