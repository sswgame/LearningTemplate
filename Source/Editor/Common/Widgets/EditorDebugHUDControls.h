/**
 * @file EditorDebugHUDControls.h
 * @brief 런타임 디버그 HUD(`DebugHUDSubsystem`)를 에디터에서 고치는 위젯입니다 — 게임 뷰 · 씬 뷰 툴바의 섹션 팝업과 환경설정의 Debug HUD 쪽이 같이 쓴다.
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
     * @struct EditorDebugHUDControls
     * @brief HUD 의 켜짐 · 섹션 · 모서리 · 불투명도를 개발 도구의 HUD 서브시스템(`DebugHUDSubsystem`)에서 바로 고칩니다. 값은 엔진 사용자 설정(`debug.*`)에 남는다 —
     *        에디터 환경설정 파일에 따로 적지 않는다(같은 값을 두 곳에 두지 않는다).
     * @details HUD 조종자가 없으면(Shipping · 테스트 호스트) 안내 한 줄만 그린다. 서브시스템을 읽고 고치는 곳은 Model 반쪽(`Widgets/Model/EditorDebugHUDControlsTarget.cpp`)의
     *          `gather` 와 명령 함수뿐이고, View 는 `EditorDebugHUDControlsState` 만 읽는다.
     */
    struct EditorDebugHUDControls
    {
        /** @brief 게임 HUD 를 켜고 끄는 단추입니다(오른쪽 클릭 = 섹션 팝업). 이름은 @p pMark 입니다. */
        static void drawMasterToggle( const utf8* pMark );
        /** @brief 등록된 섹션마다 체크 상자입니다(이름 `debugHUD.section.<이름>`). */
        static void drawSectionChecklist();
        /** @brief 모서리 · 불투명도 · 게임 안 설정 창 열기입니다. */
        static void drawLayoutParams();
        /** @brief 환경설정 창의 Debug HUD 쪽 전체(켜짐 · 섹션 · 모서리 · 불투명도)입니다. */
        static void drawPreferencesPage();
        /** @brief 바로 앞 위젯을 오른쪽 클릭하면 섹션 팝업(@p pPopupID)을 열고, 열려 있으면 그립니다. */
        static void drawSectionPopupOnRightClick( const utf8* pPopupID );

    private:
        static void drawSectionChecklist( const EditorDebugHUDControlsState& state );
        static void drawLayoutParams( const EditorDebugHUDControlsState& state );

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
