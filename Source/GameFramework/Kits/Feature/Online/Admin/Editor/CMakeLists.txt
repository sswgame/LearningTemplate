# ==============================================================================
# @file Source/GameFramework/Kits/Feature/Online/Admin/Editor/CMakeLists.txt
# @brief GM 도구 키트의 에디터 확장 — GM Tool 패널 (조회 · 지급 · 제재 · 감사 열람, 서버 없이도 도는 메모리 제공자)과 계정 키트 로그인 조립(AdminLoginSubsystem) (Dev 전용, 매니페스트 GF_EditorPlugin_Admin.module.json)
# ==============================================================================

sw_add_editor_extension(GF_EditorPlugin_Admin PANEL_VIEW_SOURCES AdminToolPanel.cpp)
