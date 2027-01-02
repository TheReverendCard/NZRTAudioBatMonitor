"""Configure the local sketch from the existing Bat settings; never print credentials."""
import argparse, json, re
from pathlib import Path

def configure(sketch, config):
    cfg = json.loads(config.read_text(encoding="utf-8-sig"))
    values = {"WIFI_SSID":cfg["wifi"]["ssid"], "WIFI_PASSWORD":cfg["wifi"]["password"],
              "BACKUP_BASE_URL":cfg["receiver"]["url"], "BACKUP_TOKEN":cfg["receiver"]["token"]}
    for key, value in values.items():
        if not isinstance(value,str) or not value or value.startswith("YOUR_") or any(ord(c)<32 for c in value):
            raise ValueError(f"Invalid/missing config value: {key}")
    if not values["BACKUP_BASE_URL"].startswith("http://"):
        raise ValueError("Receiver URL must be the private LAN HTTP endpoint.")
    values["BACKUP_BASE_URL"]=values["BACKUP_BASE_URL"].rstrip("/")
    text=sketch.read_text(encoding="utf-8-sig")
    for key,value in values.items():
        pattern=r'(const char\s*\*\s*'+key+r'\s*=\s*)"(?:\\.|[^"\\])*"'
        text,n=re.subn(pattern,lambda m:m[1]+json.dumps(value,ensure_ascii=False),text)
        if n!=1:raise ValueError(f"Expected one declaration for {key}; found {n}")
    # Keep SD primary and preserve all other project settings.
    if not re.search(r'constexpr bool FORCE_WIFI_ONLY\s*=\s*(?:false|!Recorder::device\.sd)\s*;',text):
        raise ValueError("Expected SD primary configuration; refusing to change destination automatically.")
    if "!Recorder::device.sd" in text:
        profile=sketch.with_name("RecorderProfile.h").read_text(encoding="utf-8-sig")
        if not re.search(r"^#define RECORDER_PROFILE V1$",profile,re.M):
            raise ValueError("The private V1 installer requires the default V1 profile.")
    previous=Path.home()/"Documents/ChatGPT/Bat Monitor/XiaoSD_v1.0.10/xiao_bat_overnight/xiao_bat_overnight.ino"
    if previous.is_file():
        for key in ["SITE_LATITUDE","SITE_LONGITUDE"]:
            pattern=r"(constexpr double "+key+r"\s*=\s*)([+-]?[0-9.]+)\s*;"
            m=re.search(pattern,previous.read_text(encoding="utf-8-sig"))
            if not m: raise ValueError("Check previous site setting "+key)
            text,n=re.subn(pattern+r"[^\n]*",lambda x:x[1]+m[2]+"; // restored locally",text)
            if n!=1: raise ValueError("Check site setting "+key)
    else:
        print("Check SITE_LATITUDE and SITE_LONGITUDE before deployment. Defaults are examples.")
    tmp=sketch.with_suffix('.localconfig.tmp');tmp.write_text(text,encoding='utf-8');tmp.replace(sketch)
    verified=sketch.read_text(encoding='utf-8')
    for key,value in values.items():
        pattern=r'const char\s*\*\s*'+key+r'\s*=\s*("(?:\\.|[^"\\])*")'
        match=re.search(pattern,verified)
        if not match or json.loads(match[1])!=value:raise RuntimeError(f"Verification failed: {key}")
    print('Verified four local settings, SD primary retained; no credentials displayed.')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('--sketch',type=Path,default=Path(__file__).parent/'xiao_bat_overnight/xiao_bat_overnight.ino');parser.add_argument('--config',type=Path,default=Path.home()/'Documents/Bat/bat_config.json');args=parser.parse_args();configure(args.sketch,args.config)
