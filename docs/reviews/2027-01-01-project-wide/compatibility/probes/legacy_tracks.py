"""Project captured legacy events from the pinned read-only fixture, without an upgrade."""
from contextlib import closing
import hashlib
import json
from pathlib import Path
import sqlite3
import struct

ROOT = Path(__file__).resolve().parents[5] / "tests/fixtures/historical_replays"
DB = ROOT / "legacy.sqlite"
CASES = ("ordinary", "fractional_stop", "long_notes", "lnobj", "random_1", "random_2",
         "pms_path", "pms_buffered", "orphan", "detached_head", "detached_tail")


def require(value, message):
    if not value:
        raise ValueError(message)


def source_tracks(db):
    headers = {row[0]: row[1:] for row in db.execute("SELECT * FROM replays ORDER BY id")}
    require(len(headers) == 13, "unexpected replay header count")
    rows = db.execute("""
      SELECT replay_id,event_index,action,lane,note_time_micros,song_time_micros,
             judge_time_micros,judgement,diff_micros,gauge,gauge_type,combo,score
      FROM replay_events ORDER BY replay_id,event_index
    """)
    tracks = {key: [] for key in headers}
    for key, index, *event in rows:
        require(index == len(tracks[key]), "event sequence")
        # The existing C++ event reader converts the stored gauge to float.
        event[7] = struct.unpack("=f", struct.pack("=f", event[7]))[0]
        tracks[key].append(event)
    links = list(db.execute("""
      SELECT course_replay_id,stage_index,replay_id,rest_micros_after_stage
      FROM course_replay_stages ORDER BY course_replay_id,stage_index
    """))
    return headers, tracks, links


def observe():
    manifest = json.loads((ROOT / "manifest.json").read_text())["files"]
    for path, digest in manifest.items():
        require(hashlib.sha256((ROOT / path).read_bytes()).hexdigest() == digest, path)
    # This single committed fixture has no live connection or WAL. Do not use
    # immutable mode on a running profile. See the WAL example in legacy_copy.
    with closing(sqlite3.connect(DB.as_uri() + "?mode=ro&immutable=1", uri=True)) as conn:
        conn.execute("PRAGMA query_only=ON")
        version, = conn.execute("PRAGMA user_version").fetchone()
        require(version == 13, "fixture header")
        require(conn.execute("PRAGMA integrity_check").fetchone() == ("ok",), "integrity")
        headers, tracks, links = source_tracks(conn)
        require(links == [(1, 0, 12, 1_000_000), (1, 1, 13, 0)], "course stage identity")
        standalone = set(headers) - {row[2] for row in links}
        require(standalone == set(range(1, 12)), "solo and course ownership")
        sql_count, = conn.execute("""
            SELECT COUNT(*) FROM (SELECT DISTINCT chart_sha256,random_values,
                                      final_score,created_at FROM replays)
        """).fetchone()
        # These values are *not* used to find original events. They are a
        # negative control showing what an attempted metadata merge would lose.
        require(sql_count == 10 and headers[7] == headers[8] and tracks[7] != tracks[8],
                "metadata should not identify attempts")
        print(f"legacy version={version} headers={len(headers)} solo={len(standalone)}"
              f" course-stages={len(links)} events={sum(map(len, tracks.values()))}"
              f" distinct-by-metadata={sql_count}")
        print("legacy PMS equal-headers-except-id=1",
              "id7-lanes=" + str(sorted({e[1] for e in tracks[7]})),
              "id8-lanes=" + str(sorted({e[1] for e in tracks[8]})))
        require(source_tracks(conn) == (headers, tracks, links), "repeat read")
    # Compare with captured evidence only AFTER projecting directly from SQL.
    # The extra JSON and BRD files are not counted as data in the old tables.
    course = json.loads((ROOT / "course_stage_evidence.json").read_text())
    total_inputs = 0
    for key, name in enumerate(CASES + CASES[:2], 1):
        chart = json.loads((ROOT / (name + ".json")).read_text())
        expected = chart if key <= len(CASES) else course[key - len(CASES) - 1]
        require(tracks[key] == expected["legacyEvents"], f"event drift at {key}")
        total_inputs += len(chart["input"])
    print(f"legacy equal-tracks={len(tracks)} independent-input-count={total_inputs}"
          " stage-ids=12,13 rests-us=1000000,0")
    require(hashlib.sha256(DB.read_bytes()).hexdigest() == manifest["legacy.sqlite"], "modified source")


if __name__ == "__main__":
    observe()
