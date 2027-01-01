# 호환성 실험 출력

[실행 방법과 한계](../evidence.md#commands) · [해석](../evidence.md) · [전체 목록](../matrix.csv)

설치 경로가 든 컴파일러 로그는 뺐다. 실험별 표준 출력에서 판정과 결과를 담은 행은 그대로 수록했다. 1은 참, 0은 거짓이고 상세 결과의 `recall=-1`은 열리지 않았다는 뜻이다. PMS 행에서 `pms-candidate`부터 `result-only-changed-file-blocked`까지는 [시험용 판독기](../evidence.md#pms)의 출력이다. 단곡의 `ready`와 `recall`은 현행 경로의 결과다. `db-only-facts`와 `gauge-samples`는 [채보와 입력이 없는 상태](../evidence.md#facts-only)에서 저장한 결과와 대조한 값과 게이지 표본 수다. `current` 등 시각 실험의 세 숫자는 EX, 종료 게이지, 램프 순위다. BPM의 `exact`는 기존·변경·복원 순으로 재판정 일치를 비교한다. 코스의 `session`은 관전 어댑터의 게이지 값이다.

## 첫 박의 BPM과 램프

[bpm_guide.cpp](bpm_guide.cpp) · [측정 범위와 해석](../evidence.md#guide)

```text
BPM 0-120 -> 120-120 option=OFF EX=8->8 lamp=300->300 eligibility=verified->verified exact=1/1/1
BPM 0-120 -> 120-120 option=BPM-GUIDE EX=8->8 lamp=50->300 eligibility=modified->verified exact=1/0/1
BPM 0-120 -> 120-120 option=DRAG+BPM-GUIDE EX=8->8 lamp=50->50 eligibility=modified->modified exact=1/1/1
BPM 0-180 -> 120-180 option=OFF EX=8->8 lamp=300->300 eligibility=verified->verified exact=1/1/1
BPM 0-180 -> 120-180 option=BPM-GUIDE EX=8->8 lamp=50->50 eligibility=modified->modified exact=1/1/1
BPM 0-180 -> 120-180 option=DRAG+BPM-GUIDE EX=8->8 lamp=50->50 eligibility=modified->modified exact=1/1/1
```

## 과거 단곡과 현행 경로, PMS 시험용 판독기

[historical.cpp](historical.cpp) · [측정 범위와 해석](../evidence.md#historical)

```text
ordinary rules=lr2/4 key=5->5 score=6->6 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=3 no-chart-recall=0 no-brd-actions=0 total=3->3 stored=6/6 linked=1 ready=1 stale=0 recall=6 recall-without-file=6 preserved=1
fractional_stop rules=lr2/4 key=5->5 score=10->10 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=5 no-chart-recall=0 no-brd-actions=0 total=5->5 stored=10/10 linked=1 ready=1 stale=0 recall=10 recall-without-file=10 preserved=1
long_notes rules=lr2/4 key=5->5 score=4->4 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=2 no-chart-recall=0 no-brd-actions=0 total=2->2 stored=4/4 linked=1 ready=1 stale=0 recall=4 recall-without-file=4 preserved=1
lnobj rules=lr2/4 key=5->5 score=4->4 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=2 no-chart-recall=0 no-brd-actions=0 total=2->2 stored=4/4 linked=1 ready=1 stale=0 recall=4 recall-without-file=4 preserved=1
random_1 rules=lr2/4 key=5->5 score=6->6 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=3 no-chart-recall=0 no-brd-actions=0 total=3->3 stored=6/6 linked=1 ready=1 stale=0 recall=6 recall-without-file=6 preserved=1
random_2 rules=lr2/4 key=5->5 score=2->2 exact=1 track=1 representable=1 db-only-facts=1 gauge-samples=1 no-chart-recall=0 no-brd-actions=0 total=1->1 stored=2/2 linked=1 ready=1 stale=0 recall=2 recall-without-file=2 preserved=1
pms_path rules=lr2/4 key=9->9 score=8->8 exact=1 track=1 representable=1 pms-candidate=9 detail-ex=8 fingerprint=1 same-prefix=8 old-extra-unjudged-release=1 notes-ghost-sounds=1 changed-file-blocked=1 missing-blocked=1 pms-detail-without-brd=8 result-only-changed-file-blocked=1 db-only-facts=1 gauge-samples=4 no-chart-recall=0 no-brd-actions=0 total=4->4 stored=8/8 linked=1 ready=1 stale=0 recall=8 recall-without-file=8 preserved=1
pms_buffered rules=lr2/4 key=10->9 score=8->4 exact=0 track=1 representable=1 pms-candidate=10 detail-ex=8 fingerprint=1 same-prefix=8 old-extra-unjudged-release=1 notes-ghost-sounds=1 changed-file-blocked=1 missing-blocked=1 pms-detail-without-brd=8 result-only-changed-file-blocked=1 db-only-facts=1 gauge-samples=4 no-chart-recall=0 no-brd-actions=0 total=4->4 stored=8/8 linked=1 ready=0 stale=0 recall=-1 recall-without-file=-1 preserved=1 watch=[Prepared replay chart differs from the saved result.] recall-error=[saved chart identity does not match]
orphan rules=lr2/4 key=5->5 score=0->2 exact=0 track=1 representable=1 db-only-facts=1 gauge-samples=0 no-chart-recall=0 no-brd-actions=0 total=1->1 stored=0/2 linked=1 ready=1 stale=1 recall=0 recall-without-file=0 preserved=1 watch=[score outcome facts differ]
detached_head rules=lr2/4 key=5->5 score=2->2 exact=0 track=1 representable=1 db-only-facts=1 gauge-samples=2 no-chart-recall=0 no-brd-actions=0 total=1->2 stored=2/2 linked=1 ready=1 stale=1 recall=-1 recall-without-file=-1 preserved=1 watch=[score outcome facts differ] recall-error=[saved chart setup does not match]
detached_tail rules=lr2/4 key=5->5 score=2->4 exact=0 track=1 representable=1 db-only-facts=1 gauge-samples=1 no-chart-recall=0 no-brd-actions=0 total=2->2 stored=2/4 linked=1 ready=1 stale=1 recall=2 recall-without-file=2 preserved=1 watch=[score outcome facts differ]
```

## 당시 판정기로 다시 읽기

[original_engine.py](original_engine.py) · [측정 범위와 해석](../evidence.md#historical)

```text
ordinary keys=5 notes=3 score=6 combo=3 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
fractional_stop keys=5 notes=5 score=10 combo=5 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
long_notes keys=5 notes=2 score=4 combo=2 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
lnobj keys=5 notes=2 score=4 combo=2 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
random_1 keys=5 notes=3 score=6 combo=3 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
random_2 keys=5 notes=1 score=2 combo=1 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
pms_path keys=9 notes=4 score=8 combo=4 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
pms_buffered keys=10 notes=4 score=8 combo=4 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
orphan keys=5 notes=1 score=0 combo=0 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
detached_head keys=5 notes=1 score=2 combo=0 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
detached_tail keys=5 notes=2 score=2 combo=1 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
course_ordinary keys=5 notes=3 score=6 combo=3 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
course_fractional_stop keys=5 notes=5 score=10 combo=8 facts-and-fingerprint=1 events=1 chart-ghost-sounds=1
```

## 규칙 번호를 바꾼 실험

[version_edges.py](version_edges.py) · [측정 범위와 해석](../evidence.md#versions)

```text
ruleset [rejudge,verified-EX,verified-lamp,modified-EX,modified-lamp-150,LR2-revision-gate]
lr2/2 (0, 0, 0, 0, 0, 0) -> (0, 0, 0, 0, 0, 0)
lr2/3 (1, 0, 0, 0, 0, 0) -> (1, 0, 0, 0, 0, 0)
lr2/4 (1, 1, 1, 0, 1, 1) -> (1, 0, 0, 0, 0, 1)
lr2/5 (1, 1, 1, 0, 1, 1) -> (0, 0, 0, 0, 0, 0)
lr2/6 (0, 0, 0, 0, 0, 0) -> (1, 1, 1, 0, 1, 1)
beatoraja/2 (1, 0, 0, 0, 0, 0) -> (1, 0, 0, 0, 0, 0)
beatoraja/3 (1, 1, 1, 0, 1, 0) -> (1, 0, 0, 0, 0, 0)
beatoraja/4 (1, 1, 1, 0, 1, 0) -> (0, 0, 0, 0, 0, 0)
beatoraja/5 (0, 0, 0, 0, 0, 0) -> (1, 1, 1, 0, 1, 0)
beatoraja/6 (0, 0, 0, 0, 0, 0) -> (0, 0, 0, 0, 0, 0)
separate beatoraja/2 read=1 old=(0, 0, 0, 0) new=(0, 0, 0, 0)
separate beatoraja/3 read=1 old=(1, 1, 0, 1) new=(0, 0, 0, 0)
separate beatoraja/4 read=1 old=(1, 1, 0, 1) new=(0, 0, 0, 0)
separate beatoraja/5 read=1 old=(0, 0, 0, 0) new=(1, 1, 0, 1)
separate lr2/3 read=1 old=(0, 0, 0, 0) new=(0, 0, 0, 0)
separate lr2/4 read=1 old=(1, 1, 0, 1) new=(0, 0, 0, 0)
separate lr2/5 read=1 old=(1, 1, 0, 1) new=(0, 0, 0, 0)
separate lr2/6 read=1 old=(0, 0, 0, 0) new=(1, 1, 0, 1)
```

## 구형 DB 사본의 이관

[legacy_copy.cpp](legacy_copy.cpp) · [측정 범위와 해석](../evidence.md#legacy)

```text
v2 archive raw-tables=6 charts=2 courses=1 events=1 touches=1 covers=1 stage-links=1 WAL-included=1
v2 open=1 version=21 raw-tables=0 charts=2 courses=1 score11=1234 partial=2 original-version=2 archive-version=2 archive-raw-tables=6
v2 open=2 version=21 raw-tables=0 charts=2 courses=1 score11=1234 partial=2 original-version=2 archive-version=2 archive-raw-tables=6
v13 archive raw-tables=6 charts=2 courses=1 events=0 touches=0 covers=0 stage-links=0 WAL-included=1
v13 open=1 version=21 raw-tables=0 charts=2 courses=1 score11=1111 partial=0 original-version=13 archive-version=13 archive-raw-tables=6
v13 open=2 version=21 raw-tables=0 charts=2 courses=1 score11=1111 partial=0 original-version=13 archive-version=13 archive-raw-tables=6
legacy list=1 recall=0 watch=0 IR=0
```

## 수정 전 코스 기록을 후보판에서 두 번 열기

[course_profiles.py](course_profiles.py) · [측정 범위와 해석](../evidence.md#courses)

```text
writer=baseline reader=baseline
beatoraja 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/5 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 5/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 9/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/7 ["ln"] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/7 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/7 ["gauge_lr2"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=6 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
writer=baseline reader=candidate
beatoraja 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/5 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 5/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 9/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/7 ["ln"] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/7 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/7 ["gauge_lr2"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=6 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
preserved open=1 profiles=11 stages=22 identical-BRDs=3
writer=baseline reader=candidate
beatoraja 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/5 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 5/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 9/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/7 ["ln"] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
beatoraja 7/9 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/7 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/7 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/9 [] attached=0 ready=0 saved=8 [The saved course result has no replay file reference.]
lr2 7/7 ["gauge_lr2"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=6 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
preserved open=2 profiles=11 stages=22 identical-BRDs=3
writer=candidate reader=candidate
beatoraja 7/7 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/5 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=2 export-shared-drift=1 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/9 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=4 export-shared-drift=1 export-stage-drift=0 watch-retry-options=ok
beatoraja 5/7 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=3 export-shared-drift=1 export-stage-drift=0 watch-retry-options=ok
beatoraja 9/7 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=3 export-shared-drift=1 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/7 ["ln"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/9 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
beatoraja 7/7 ["gauge_7k"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=3 session=3 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/7 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/9 [] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=1 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
lr2 7/7 ["gauge_lr2"] attached=1 ready=1 saved=8 judged=8 combo=4 stale=0 requested=6 session=6 export-shared-drift=0 export-stage-drift=0 watch-retry-options=ok
```

## DP FLIP과 저장 후 재개방

[flip_roundtrip.cpp](flip_roundtrip.cpp) · [측정 범위와 해석](../evidence.md#flip)

```text
DP normal saved-flip=0 swaps=0 lane=0->0 EX=10->10 ready=1 stale=0 inputs=10 records-preserved=1
DP reused saved-flip=1 swaps=0 lane=0->8 EX=10->0 ready=1 stale=1 inputs=10 records-preserved=1
DP once saved-flip=1 swaps=1 lane=8->8 EX=10->10 ready=1 stale=0 inputs=10 records-preserved=1
DP twice saved-flip=1 swaps=2 lane=0->8 EX=10->0 ready=1 stale=1 inputs=10 records-preserved=1
```

## 갱신 경계와 입력

[update_history.cpp](update_history.cpp) · [측정 범위와 해석](../evidence.md#timing)

```text
timing held without=2/90/800 with=2/60/0 current=2/90/300 same-BRD=1 distinct-results=1 restored-facts-and-events=1
timing unheld without=2/72/0 with=2/90/800 current=2/72/0 same-BRD=1 distinct-results=1 restored-facts-and-events=1
timing HCN without=4/60/0 with=4/100/800 current=4/60/0 same-BRD=1 distinct-results=1 restored-facts-and-events=1
timing miss without=2/94/300 with=2/100/300 current=2/94/300 same-BRD=1 distinct-results=1 restored-facts-and-events=1
timing guide without=2/90/800 with=0/14/0 current=2/90/300 same-BRD=1 distinct-results=1 restored-facts-and-events=1
```

## 구형 판정 이벤트

[legacy_tracks.py](legacy_tracks.py) · [측정 범위와 해석](../evidence.md#tracks)

```text
legacy version=13 headers=13 solo=11 course-stages=2 events=79 distinct-by-metadata=10
legacy PMS equal-headers-except-id=1 id7-lanes=[0, 1, 5, 8] id8-lanes=[0, 1, 9, 12]
legacy equal-tracks=13 independent-input-count=72 stage-ids=12,13 rests-us=1000000,0
```

## 긴 HCN의 이력 용량

[hcn_budget.py](hcn_budget.py) · [측정 범위와 해석](../evidence.md#hcn)

```text
HCN seconds=1 history=42 baseline=1 sized=1 same-history=1 matched=1 capped4096=1 EX=28
HCN seconds=116.6 history=4088 baseline=1 sized=1 same-history=1 matched=1 capped4096=1 EX=28
HCN seconds=116.8 history=4095 baseline=1 sized=1 same-history=1 matched=1 capped4096=1 EX=28
HCN seconds=117 history=4102 baseline=0 sized=1 same-history=1 matched=1 capped4096=0 EX=28
HCN seconds=120 history=4207 baseline=0 sized=1 same-history=1 matched=1 capped4096=0 EX=28
```
