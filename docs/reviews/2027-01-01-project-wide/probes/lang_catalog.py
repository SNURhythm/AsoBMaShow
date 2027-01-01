"""저장소 루트에서 python3 -B로 실행한다. 파일과 Git 상태는 변경하지 않는다."""
import json
from pathlib import Path
import runpy


sort_catalog = runpy.run_path("scripts/sort_translation_keys.py")["sorted_catalog"]
fixture = b'''{"test.zulu.label", "Zulu",
 "Zulu-ko", "Zulu-ja", "Zulu-CN", "Zulu-TW"},
{"test.alpha.label", "Alpha",
 "Alpha-ko", "Alpha-ja", "Alpha-CN", "Alpha-TW"},
'''


def rows(data):
    return json.loads("[" + data.decode().replace("{", "[").replace("}", "]").rstrip(",\n") + "]")


print("정렬 전", rows(fixture))
print("정렬 후", rows(sort_catalog(fixture)))
catalog = Path("src/i18n/Messages.inc").read_bytes()
print("기존 표 보존", sort_catalog(catalog) == catalog)
