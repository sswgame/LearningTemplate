/**
 * @file DebugHUDSubsystem.h
 * @brief 런타임 디버그 오버레이 HUD 입니다(개발 도구 `DevTools` — 배포 빌드는 짓지 않는다). 게임 창, 에디터 게임 뷰, 모든 Dev 실행에서 런타임 UI 위에 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/DevOverlay/DevOverlayScreensSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

SW_EXTERN_TEST_GLOBAL_VARIABLE( bool, gv_debugHUD );                     ///< 디버그 HUD 표시(사용자 설정 debug.hud).
SW_EXTERN_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_debugHUDSections ); ///< 섹션 켬과 끔 텍스트입니다(DebugHUDSectionState).
SW_EXTERN_TEST_GLOBAL_VARIABLE( int32, gv_debugHUDCorner );              ///< HUD 모서리 `UICorner` 번호입니다(설정 `debug.hudCorner` 의 선택지 차례).
SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE( float32, gv_debugHUDOpacity );     ///< HUD 불투명도 0.2~1.
namespace sw
{
    struct DebugHUDSectionRegistration;
    class InputMap;
    class UISubsystem;
    class UserSettingsSubsystem;

    /**
     * @class DebugHUDSubsystem
     * @brief 디버그 HUD 를 제어하는 컨트롤러입니다. 마스터 단축키, 켜짐 상태, HUD 화면과 설정 창을 관리합니다(언리얼의 `stat`, Godot 의 디버그 모니터에 해당).
     * @details 상태는 사용자 설정(`engine/settings/debug_hud.settings.xml`의 `debug.hud`, `debug.hudSections`, `debug.hudCorner`, `debug.hudOpacity`)이고
     *          전역 변수(`gv_debugHUD*`)가 그 대상이다. 쓰기는 설정 매니저를 거쳐 사용자 파일에 남는다(스키마가 없으면 전역 변수에 바로 쓴다).
     *
     *          - HUD 화면은 게임 UI 스택 밖의 개발 화면(`DevOverlayScreensSubsystem`)이라서 포커스, 포인터, 게임 입력을 받지 않는다. 켜진 섹션만 4 Hz 로 본문을 부르고 줄을 다시 쓴다.
     *          - 설정 창(`engine/ui/screens/debug_hud.ui.xml`)은 모달이라 열린 동안만 UI 가 입력을 가진다(`UISubsystem::isGameInputBlocked`).
     *          - 꺼져 있으면 프레임 비용은 디버그 키 맵 액션 하나를 읽는 것뿐이다(할당 없음).
     *          - `kUsesFrameProfiler` 섹션이 보이는 동안 `FrameProfilerSubsystem` 를 켜고, HUD 가 켠 것이면 감출 때 끈다.
     *
     *          게임 스레드에서만 쓴다. 개발 도구(`DevToolsHostSubsystem`)가 기동 단계 서브시스템으로 더하고 씬 틱 뒤(`UISubsystem::update` 앞)에 `update` 를 부른다.
     */
    class SW_DEV_TOOLS_API DebugHUDSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "DebugHUDSubsystem", MemoryTag::EngineMisc );
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules; ///< 에디터의 HUD 조작 · 감시 값이 찾는다
        // 설정 스키마(Dev 기동이 엔진과 게임 스키마 뒤에 덧붙인다)와 섹션 체크 상자 창 문서는 엔진 기본 에셋 표가 기준이다
        // (`EngineDefaultAssets::_debugHUDSettingsSchema` · `_uiDebugHUD`, 창은 `UISubsystem::getEngineDefaultAssets()._uiDebugHUD.get()`).
        /** @brief 디버그 키 입력 맵(`engine/input/actions/default.input.xml`) Debug 레이어의 마스터 단축키 액션입니다(Ctrl+F3). */
        static constexpr const utf8* kToggleActionName = "DebugHUDToggle";
        /** @brief HUD 패널 위젯 이름입니다(레이아웃 덤프와 감시 값이 찾습니다). */
        static constexpr const utf8* kPanelName = "DebugHUDPanel";
        /** @brief 불투명도 범위입니다(설정 정의와 같으며, 0 이면 HUD 를 켜도 보이지 않습니다). */
        static constexpr float32 kMinOpacity = 0.2f;
        static constexpr float32 kMaxOpacity = 1.0f;

        /**
         * @brief UI 시스템 · 개발 화면 목록과 설정 출처를 잇습니다. 개발 도구(`DevToolsHostSubsystem`)가 UI 가 있는 기동 단계 범위에 더한다.
         * @param overlay HUD 화면을 올리는 개발 화면 목록입니다(HUD 보다 먼저 서 있어야 한다).
         * @param pSettings 설정 매니저입니다(nullptr 이거나 HUD 스키마를 읽지 않았으면 전역 변수에 바로 씁니다).
         */
        DebugHUDSubsystem( UISubsystem& ui, DevOverlayScreensSubsystem& overlay, UserSettingsSubsystem* pSettings );
        ~DebugHUDSubsystem() override;
        DebugHUDSubsystem( const DebugHUDSubsystem& )            = delete;
        DebugHUDSubsystem& operator=( const DebugHUDSubsystem& ) = delete;

        void                    shutdownSubsystem() override { shutdown(); }
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief UI 가 서는 호스트(클라이언트)에서만 선다 — UI 화면 위에 그린다. */
        SubsystemHostMask getSubsystemHost() const override { return EngineSubsystemHost::kClient; }
        /**
         * @brief 프레임마다(`UISubsystem::update` 앞) 마스터 단축키, 켜짐 상태, HUD 화면 열기와 닫기, 프로파일러, 닫힌 창의 설정 확정을 순서대로 처리합니다.
         * @param pShellMap 디버그 키 입력 맵입니다(없으면 단축키를 보지 않습니다).
         */
        void update( const InputMap* pShellMap );

        /** @brief 사용자가 HUD 를 켰으면 true 입니다(`gv_debugHUD`). 자동화 실행 상태로만 뜬 HUD 는 세지 않는다(`isRunStatusShown`). */
        bool isShown() const;
        /**
         * @brief 자동화 실행 상태 섹션(`DebugHUDSectionFlag::kAutomationRun`)을 그릴 때면 true 입니다 — 시나리오가 있고(`IAutomationRuntime::findRunStatus`),
         *        창이 보이는 실행이며(`MainWindowSubsystem::shouldRenderOffScreen` 이 false), `gv_debugHUDScenario` 가 켜져 있을 때.
         * @details 사용자 설정에 쓰지 않는다 — 실행 중에만 HUD 화면을 띄운다. 그 화면은 게임 UI 스택 밖이라 사진 · 골든 · 에디터 UI 캡처에 들지 않는다(`DevOverlayScreensSubsystem`).
         *          언리얼 Automation 이 테스트 중 화면 구석에 상태를 띄우는 것(Gauntlet 의 테스트 상태 표시)과 같은 자리이고, 실행기는 HUD 를 모른다(읽기 창구만 낸다).
         */
        bool isRunStatusShown() const;
        /** @brief HUD 화면이 섹션 @p registration 을 그릴지입니다 — 사용자 섹션은 사용자 켜짐과 섹션 켜짐, 자동화 실행 상태 섹션은 `isRunStatusShown`. */
        bool shouldDrawSection( const DebugHUDSectionRegistration& registration ) const;
        /** @brief HUD 를 켜거나 끕니다(설정 `debug.hud`, 저장됩니다). 화면은 다음 `update` 가 엽니다. */
        void setShown( bool bShown );
        /** @brief 섹션이 켜져 있으면 true 입니다(설정 텍스트와 등록 기본값 기준). */
        static bool isSectionShown( const DebugHUDSectionRegistration& registration );
        /** @brief 섹션을 켜거나 끕니다(설정 `debug.hudSections`). 등록되지 않은 이름이면 false 입니다. */
        [[nodiscard]] bool setSectionShown( string_view name, bool bShown );
        /** @brief 등록된 섹션 중 켜진 것의 수입니다(HUD 가 꺼져 있어도 셉니다). */
        static uint32   getShownSectionCount();
        static UICorner getCorner();
        /** @brief 모서리를 바꿉니다(설정 `debug.hudCorner`). */
        void           setCorner( UICorner corner );
        static float32 getOpacity();
        /** @brief 불투명도를 바꿉니다(설정 `debug.hudOpacity`, 0.2..1 로 제한합니다). */
        void setOpacity( float32 opacity );

        /** @brief 설정 창을 엽니다(이미 열려 있으면 그대로 둡니다). 열지 못하면(문서 오류) false 입니다. */
        [[nodiscard]] bool openWindow();
        bool               isWindowOpen() const;
        /** @brief HUD 화면이 열려 있으면 true 입니다(켜짐과 다음 `update` 사이에는 다를 수 있습니다). */
        bool isScreenOpen() const;
        /** @brief HUD 화면이 지금 그리는 사용자 섹션 수입니다(화면이 없으면 0. 감시 값 `DebugHUDSubsystem.SectionCount` — 실행 상태 섹션은 세지 않아 보이는 실행과 숨김 실행의 값이 같다). */
        uint32 getDrawnSectionCount() const;
        /** @brief HUD 화면이 섹션 @p name 을 그리고 있으면 true 입니다(감시 값 `DebugHUDSubsystem.SectionShown`). */
        bool isSectionDrawn( string_view name ) const;
        /**
         * @brief HUD 패널이 실제로 놓인 모서리를 구합니다(지난 레이아웃 결과이며, 패널 가운데가 뷰포트의 어느 4 분면에 있는지로 판정).
         * @return 화면이 없거나 아직 배치 전이면 false 입니다.
         */
        [[nodiscard]] bool tryGetArrangedCorner( UICorner& outCorner ) const;

        /** @brief `topLeft`, `topright`, `0`..`3` 을 모서리로 읽습니다(대소문자 무시). */
        [[nodiscard]] static bool tryParseCorner( string_view text, UICorner& outCorner );
        /** @brief 설정 선택지 이름(`topLeft` 등)입니다. */
        static const utf8* getCornerName( UICorner corner );

    private:
        /** @brief 사용자 설정 id 와 그 설정이 대상으로 삼는 전역 변수입니다(스키마 `debug_hud.settings.xml` 의 짝을 한 곳에 둔다). */
        struct SettingTarget
        {
            const utf8* _pSettingID;
            const utf8* _pVariableName;
        };
        static constexpr SettingTarget kShownSetting{ "debug.hud", SW_GLOBAL_VARIABLE_NAME( gv_debugHUD ) };
        static constexpr SettingTarget kSectionsSetting{ "debug.hudSections", SW_GLOBAL_VARIABLE_NAME( gv_debugHUDSections ) };
        static constexpr SettingTarget kCornerSetting{ "debug.hudCorner", SW_GLOBAL_VARIABLE_NAME( gv_debugHUDCorner ) };
        static constexpr SettingTarget kOpacitySetting{ "debug.hudOpacity", SW_GLOBAL_VARIABLE_NAME( gv_debugHUDOpacity ) };

        /** @brief 화면과 창을 닫고 HUD 가 켠 프로파일러를 끕니다. */
        void shutdown();
        /** @brief 설정 @p setting 에 @p value 를 쓰고 확정합니다. 스키마가 없으면 그 전역 변수에 바로 씁니다. */
        void writeSetting( const SettingTarget& setting, string_view value );
        /** @brief HUD 화면을 @p bShowScreen 에 맞춰 열거나 닫습니다(사용자 켜짐 또는 실행 상태). */
        void syncScreen( bool bShowScreen );
        /** @brief 이 실행이 창을 띄우지 않는 무인 실행인지를 처음 한 번 읽어 둡니다(`MainWindowSubsystem::shouldRenderOffScreen`). */
        void readRunVisibility();
        /** @brief 보이는 섹션이 프로파일러를 쓰면 켜고, HUD 가 켠 것을 더 쓰지 않으면 끕니다. */
        void syncFrameProfiler();
        /** @brief 등록(판 번호)이나 켜짐 글이 바뀌었으면 섹션 목록을 다시 가릅니다(켜진 것 · 꺼졌어도 부를 것 · 프로파일러를 쓰는가). */
        void refreshSectionCache();
        /** @brief 켜진 섹션의 도형과 비주얼 로거의 같은 분류 기록(이번 프레임)을 디버그 드로우 큐에 넣습니다. HUD 가 꺼져 있으면 `kDrawsWhileHidden` 섹션만 부른다. */
        void drawSections();

    private:
        UISubsystem*                               _pUI;
        DevOverlayScreensSubsystem*                _pOverlay;
        UserSettingsSubsystem*                     _pSettings;
        hashed_string                              _toggleAction;
        DevOverlayOwnedScreen                      _screen;                     ///< HUD 화면입니다(개발 화면 목록이 들고 있으며, 없으면 무효).
        UIOwnedScreen                              _window;                     ///< 설정 창입니다(모달이며, 없으면 무효).
        MonotonicNanoseconds                       _lastFrame;                  ///< 지난 `update` 시각입니다(프레임 시간 기록).
        uint64                                     _seenSectionRevision;        ///< `refreshSectionCache` 가 마지막으로 본 레지스트리 판 번호입니다(처음은 아무 판과도 다른 값).
        vector<const DebugHUDSectionRegistration*> _listShownSection;           ///< 켜진 사용자 섹션입니다(`refreshSectionCache`).
        vector<const DebugHUDSectionRegistration*> _listHiddenSection;          ///< 꺼졌지만 걷는 부름을 받는 섹션입니다(`DebugHUDSectionFlag::kDrawsWhileHidden`).
        FrameProfilerEnableRequest                 _profilerRequest;            ///< 프로파일러 섹션을 보이는 동안 건 켜 둘 요청입니다(감출 때 놓습니다).
        uint32                                     _seenSectionStateGeneration; ///< `refreshSectionCache` 가 마지막으로 본 `gv_debugHUDSections` 의 세대입니다(프레임마다 글을 복사하지 않는다).
        uint8                                      _bSectionsNeedProfiler : 1;  ///< 켜진 섹션 중 프로파일러를 쓰는 것이 있는지의 캐시입니다(판 번호 · 상태 글이 같으면 다시 세지 않습니다).
        uint8                                      _bRunVisibilityRead    : 1;  ///< `readRunVisibility` 가 읽었다
        uint8                                      _bOffScreenRun         : 1;  ///< 창을 띄우지 않는 무인 실행이다 — 실행 상태 섹션을 그리지 않는다
        [[maybe_unused]] uint8                     _reserved              : 5;
    };
} // namespace sw
