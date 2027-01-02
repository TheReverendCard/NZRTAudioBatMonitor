"""Run synthetic header regressions with the project's existing Arduino stubs."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
import argparse
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("--compiler",default="c++")
cc=parser.parse_args().compiler
stubs = here/"stubs"
project = here.parent/"overlay/nzrt"
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    work = Path(tmp)
    for name in ["Arduino.h", "Stream.h", "esp_heap_caps.h", "esp_timer.h"]:
        shutil.copyfile(stubs/name, work/name)
    for name in ["GuardSignals.h", "GuardPolicy.h", "RTJournalPolicy.h", "RTLogSpool.h"]:
        shutil.copyfile(project/name, work/name)
    shutil.copyfile(project/"WildlifeJournal.h", work/"WildlifeJournal.h")
    shutil.copyfile(here/"test_journal.cpp", work/"test_journal.cpp")
    stub = (stubs/"SPIFFS.h").read_text("utf8")
    stub = stub.replace("struct Store {", "struct Store {size_t shortAt=0,flipAt=0,largest=0;")
    stub = stub.replace("size_t k=store.shortWrite?n/2:n;",
                        "store.largest=std::max(n,store.largest);"
                        "size_t k=(store.shortWrite||store.shortAt==store.writes)?n/2:n;")
    stub = stub.replace("void flush(){", "void flush(){if(store.flipAt==store.writes)"
                        "store.files[key][store.files[key].size()-(store.writes==1?4:8100)]^=1;")
    (work/"SPIFFS.h").write_text(stub, encoding="utf8")
    exe=work/("journal.exe" if os.name=="nt" else "journal")
    if Path(cc).stem.lower()=="cl":
        cmd=[cc,"/nologo","/std:c++17","/O2","/EHsc","/I.","test_journal.cpp","/Fe:"+str(exe)]
    else:
        cmd=[cc,"-std=c++17","-O2","-I.","test_journal.cpp","-o",str(exe)]
    subprocess.run(cmd,cwd=work,check=True,timeout=120)
    subprocess.run([str(exe)],cwd=work,check=True,timeout=45)
