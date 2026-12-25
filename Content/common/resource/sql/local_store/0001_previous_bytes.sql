-- 직전 세대 — 바로 앞 쓰기가 덮은 봉투다. 지금 봉투의 검사가 지면(밖에서 고친 DB, 장치 결함) 이것으로 돌아간다. 한 번만 쓴 슬롯은 NULL 이다.
ALTER TABLE sw_local_slot ADD COLUMN previous_bytes {{blob}};
