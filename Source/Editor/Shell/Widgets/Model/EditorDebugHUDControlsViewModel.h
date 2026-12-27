/**
 * @file EditorDebugHUDControlsViewModel.h
 * @brief 디버그 HUD 조종 위젯(`EditorDebugHUDControls`)이 그릴 값과 명령입니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw::editor
{
    /** @brief HUD 섹션 체크 상자 한 줄의 값입니다. 사용자가 켜고 끄는 섹션만 담는다(실행이 켜는 섹션은 빠진다). */
    struct EditorDebugHUDSectionRow
    {
        const utf8* _pName;
        const utf8* _pTitle;
        bool        _bShown;
    };

    /** @brief 위젯이 한 번 그릴 때 읽는 HUD 값입니다(ViewState). 이름 · 제목 글은 등록 줄의 정적 글이라 그리는 동안 산다. */
    struct EditorDebugHUDControlsState
    {
        vector<EditorDebugHUDSectionRow> _listSection;
        vector<const utf8*>              _listCornerName; ///< `UICorner` 차례의 모서리 이름
        int32                            _corner{ 0 };
        float32                          _opacity{ 1.0f };
        float32                          _minOpacity{ 0.0f };
        float32                          _maxOpacity{ 1.0f };
        bool                             _bAvailable{ false }; ///< HUD 서브시스템이 섰다(UI 없는 실행 · 테스트 호스트 · Shipping 은 false)
        bool                             _bShown{ false };
    };

    /**
     * @struct EditorDebugHUDControlsViewModel
     * @brief 개발 도구의 HUD 서브시스템(`DebugHUDSubsystem`)을 읽고 고치는 창구입니다. 상태가 없다 — 값의 주인은 HUD 서브시스템이고 엔진 사용자 설정(`debug.*`)에 남는다.
     */
    struct EditorDebugHUDControlsViewModel
    {
        /** @brief HUD 서브시스템과 섹션 등록표에서 그릴 값을 채웁니다. HUD 가 없으면 `_bAvailable` 만 false 로 둔다. */
        static void gather( EditorDebugHUDControlsState& outState );
        /** @brief `_bAvailable` · `_bShown` 만 채웁니다. 툴바 단추는 프레임마다 그려지므로 섹션 등록표를 잠그고 복사하는 `gather` 를 부르지 않는다. */
        static void gatherToggle( EditorDebugHUDControlsState& outState );
        static void setShown( bool bShown );
        /** @brief 섹션 켜짐을 바꿉니다. 그 사이 등록이 풀렸거나 HUD 가 없으면 false 입니다. */
        [[nodiscard]] static bool setSectionShown( const utf8* pName, bool bShown );
        static void               setCorner( int32 corner );
        static void               setOpacity( float32 opacity );
        /** @brief 게임 안 HUD 설정 창을 엽니다. 열지 못했으면 false 입니다(까닭은 HUD 가 로그에 적는다). */
        [[nodiscard]] static bool openWindow();
    };
} // namespace sw::editor
