# ==============================================================================
# @file Source/Game/Framework/Kits/Feature/Network/NetDestruction/CMakeLists.txt
# @brief 파괴 네트워킹 키트 — 사건(신뢰 순서 · 번호) · 덩어리 자세 보간 · 늦은 참가 스냅숏 · 해시 어긋남 바로잡기 (파괴를 쓰는 네트워크 게임만 링크)
# ==============================================================================

sw_add_game_framework_kit(Game_NetDestruction) # 사건 · 해시 대조의 결정성 표시는 표 `Config/Build/DeterministicSources.json` 이 정한다
