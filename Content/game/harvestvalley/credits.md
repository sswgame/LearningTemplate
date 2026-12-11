# 농장 마을 — 에셋 출처

| 파일 | 원본 | 라이선스 |
|------|------|----------|
| `raw/game/harvestvalley/models/crops_corn_*.glb` · `raw/game/harvestvalley/models/crops_leafs_*.glb` · `raw/game/harvestvalley/models/crop_*.glb` · `raw/game/harvestvalley/models/tent_*.glb` · `raw/game/harvestvalley/models/log.glb` · `raw/game/harvestvalley/models/stump_*.glb` | Kenney "Nature Kit" (<https://kenney.nl/assets/nature-kit>) — 작물 단계(옥수수 · 잎) · 다 자란 작물(순무 · 당근 · 호박) · 천막 · 장작 · 그루터기 | CC0 1.0 |

- 허브 농장의 Nature Kit 모델(`raw/game/harvestvalley/models/`)은 내려받은 그대로다 — UniGLTF 출력이라 씬 루트로 자식 노드를 적어 glTF 2.0 을 어기지만 임포터가 맨 위 조상(`tmpParent`)으로 바꿔 읽고 경고한다. 텍스처가 없고 색은 임포터가 정점 색으로 굽는다.
