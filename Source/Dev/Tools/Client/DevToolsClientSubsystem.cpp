#include "pch.h"

#include "Core/Base/LowLevelObserverUtil.h"
#include "Core/Base/PlatformOSHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Client/Audio/AudioDumpSubsystem.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationScratchWorkspace.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationUserDataRoot.h"
#include "Dev/Tools/Client/Capture/OverdrawMeasureSubsystem.h"
#include "Dev/Tools/Client/Capture/PortraitRenderer.h"
#include "Dev/Tools/Client/Capture/StartupCaptureSubsystem.h"
#include "Dev/Tools/Client/DebugHUD/DebugHUDSubsystem.h"
#include "Dev/Tools/Client/DevOverlay/DevOverlayScreensSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderHotReloadSubsystem.h"
#include "Dev/Tools/Client/Shader/ShaderRecompiler.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/DevConsoleController.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/Diagnostics/CrashInjector.h"
#include "Dev/Tools/IDevToolsClientSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Input/DebugKeyActionsSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Window/PlatformThermal.h"
#include "Engine/Platform/Window/SplashSubsystem.h"
#include "Engine/Platform/Window/SplashWindow.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Renderer/EngineRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketBuilder.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/Rendering/Renderer/RenderThread.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Subsystem/EngineDevArguments.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/Widget/UIBrush.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "sw/config/DefaultInputActions.gen.h"

#include <utility>

// 에디터 호스트 모듈은 동적 모듈 구성에만 있다(정적 구성은 `Dev/Tools/Host/Client` 를 짓지 않는다 — DevTools CMakeLists).
#if SW_WITH_DYNAMIC_MODULES
    #include "Dev/Tools/Host/Client/EditorHostModule.h"
#endif

namespace sw
{
    /** @brief `-gv_meshLodForce=N` — 메시 LOD 를 화면 오차와 상관없이 단계 N 으로 그립니다(-1 이면 화면 오차로 고른다). 활성 씬에만 건다(에디터 미리보기 씬은 자기 고정을 쓴다). 언리얼 `r.ForceLOD` 자리. */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_meshLodForce, MeshLODSubsystem::kPickByScreenError, "Draw every LOD mesh of the active scene at this LOD level regardless of screen error (-1 = pick by screen error)" );
    /** @brief `-gv_autoRenderScaleForce=S` — 자동 렌더 배율을 S(0 초과 1 이하)로 고정합니다. 0 이면 끔(조정기 경로). 시나리오 dev/game/automation/effects/render_scale_step 이 쓴다. 언리얼 `r.DynamicRes.TestScreenPercentage` 자리. */
    SW_TEST_GLOBAL_VARIABLE( float32, gv_autoRenderScaleForce, 0.0f,
                             "Pin the auto render scale of the main view to this value (0..1] regardless of GPU time - deterministic scale steps for scenarios and measurement, 0 = off" );
    /** @brief `-gv_thermalStatusForce=<이름>` — 자동 렌더 배율이 볼 열 상태를 고정합니다(`ThermalStatus`, Unknown 이면 플랫폼 질의). 열 상태를 알려 주지 않는 데스크톱에서 열 반응을 시험한다. */
    SW_TEST_GLOBAL_VARIABLE( ThermalStatus, gv_thermalStatusForce, ThermalStatus::Unknown,
                             "Pretend the device is in this thermal state for the auto render scale (None, Light, Moderate, Severe, Critical, Emergency, Shutdown; Unknown = ask the platform)" );
    /**
     * @brief `-gv_crashTest=N`: 기동 때(렌더러 뒤) 일부러 크래시를 냅니다(리포트 경로 검증용). N 은 `CrashInjectionType` 입니다.
     * @details 크래시 리포트 경로를 실제로 확인하는 유일한 방법이다(리포트는 크래시가 나야만 만들어진다).
     */
    SW_TEST_GLOBAL_VARIABLE( int32, gv_crashTest, 0, "일부러 크래시를 내 리포트 경로를 검증합니다 (1=널 쓰기 2=스택 오버플로 3=작업 스레드 스택 오버플로 4=abort 5=순수 가상 호출)" );
    /**
     * @brief `-gv_deviceLostPolicy=<정책>`: 장치 분실 정책을 설정 파일(`EngineConfig::_deviceLostPolicy`) 대신 고릅니다. `None` 이면 설정 값을 쓴다.
     * @details 설정 파일을 고치지 않고 Recreate 길을 끝까지 본다(`device_recreate.scenario.xml` 의 `<Launch variable="gv_deviceLostPolicy" value="Recreate"/>`). 리플렉션 enum 이라 정책이 아닌 값은 명령줄에서 거절된다.
     */
    SW_TEST_GLOBAL_VARIABLE( RHIDeviceLostPolicy, gv_deviceLostPolicy, RHIDeviceLostPolicy::None, "장치 분실 정책 덮기 (None=EngineConfig 값, Quit, Recreate — 시나리오가 Recreate 길을 끝까지 볼 때)" );

    namespace
    {
        /** @brief 이 파일이 고치는 비공개 멤버입니다(`PrivateField`). */
        template <typename TName>
        constexpr UnboundPrivateField kDevToolsClientField{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_forcedAutoRenderScale> kDevToolsClientField<struct ForcedAutoRenderScale>{};
        template <>
        constexpr PrivateField<&RenderPacketViewSetup::_forcedThermalStatus> kDevToolsClientField<struct ForcedThermalStatus>{};

        /**
         * @class DevConsoleScreen
         * @brief 창 위쪽 가로 전체의 패널 하나와 줄마다 글 위젯 하나입니다. 줄 수가 같으면 글과 색만 바꾼다(같은 글이면 무효화도 없다).
         */
        class DevConsoleScreen final : public UIScreen
        {
        public:
            static constexpr float32 kFontSize = 14.0f;
            static constexpr float4  kPanelColor{ 0.07f, 0.08f, 0.1f, 0.92f };
            static constexpr float4  kLineColor{ 0.84f, 0.86f, 0.9f, 1.0f };
            static constexpr float4  kErrorColor{ 1.0f, 0.47f, 0.43f, 1.0f };
            static constexpr float4  kInputColor{ 1.0f, 0.86f, 0.47f, 1.0f };
            static constexpr float4  kPanelPadding{ 8.0f, 6.0f, 8.0f, 6.0f }; ///< 좌 · 위 · 우 · 아래
            static constexpr float32 kLineSpacing = 2.0f;

            DevConsoleScreen( const UIScreenDef& desc, unique_ptr<Widget> root, WidgetID column )
                : UIScreen{ desc, std::move( root ) }
                , _column{ std::move( column ) }
            {
            }

            static unique_ptr<DevConsoleScreen> create()
            {
                unique_ptr<CanvasPanel> root  = make_unique<CanvasPanel>();
                unique_ptr<BorderPanel> panel = make_unique<BorderPanel>();
                panel->setName( hashed_string( "DevConsolePanel" ) );
                panel->setBackground( UIBrush::makeSolid( kPanelColor, 0.0f ) );
                panel->setContentPadding( kPanelPadding );
                // 위 가장자리에 붙고 가로로 늘어난다. 높이는 줄 수를 따른다.
                WidgetLayoutSlot slot = panel->getLayoutSlot();
                slot._anchorMin       = float2{ 0.0f, 0.0f };
                slot._anchorMax       = float2{ 1.0f, 0.0f };
                slot._offsetMin       = float2{ 0.0f, 0.0f };
                slot._offsetMax       = float2{ 0.0f, 0.0f };
                slot._bAutoSize       = true;
                slot._growVertical    = UIGrowDirection::End;
                panel->setLayoutSlot( slot );
                unique_ptr<BoxPanel> column = make_unique<BoxPanel>();
                column->setOrientation( UIOrientation::Vertical );
                column->setSpacing( kLineSpacing );
                const WidgetID columnID = column->getID();
                (void)panel->addChild( std::move( column ) );
                (void)root->addChild( std::move( panel ) );

                UIScreenDef desc{};
                desc._bTakesFocus = false;
                desc._bShowCursor = false;
                return sw::make_unique<DevConsoleScreen>( desc, std::move( root ), columnID );
            }

            void present( const vector<DevConsoleLine>& listLine )
            {
                PanelWidget* pColumn = static_cast<PanelWidget*>( getTree().findWidgetByID( _column ) );
                if ( pColumn == nullptr )
                    return;
                const uint32 lineCount = static_cast<uint32>( listLine.size() );
                if ( pColumn->getChildCount() != lineCount )
                {
                    pColumn->clearChildren();
                    for ( uint32 index = 0; index < lineCount; ++index )
                    {
                        unique_ptr<TextWidget> text  = make_unique<TextWidget>();
                        TextLayoutStyle        style = text->getTextStyle();
                        style._fontSize              = kFontSize;
                        text->setTextStyle( style );
                        text->setLocalized( false ); // 개발 도구라 번역하지 않는다(명령 · 값 그대로)
                        (void)pColumn->addChild( std::move( text ) );
                    }
                }
                for ( uint32 index = 0; index < lineCount; ++index )
                {
                    TextWidget*   pText  = static_cast<TextWidget*>( pColumn->getChild( index ) );
                    const bool    bInput = index + 1 == lineCount;
                    const bool    bError = listLine[index]._bError == SW_TRUE;
                    const float4& color  = bInput ? kInputColor : ( bError ? kErrorColor : kLineColor );
                    pText->setColor( color );
                    pText->setText( listLine[index]._text );
                }
            }

        private:
            WidgetID _column;
        };

        /**
         * @class DevConsoleOverlay
         * @brief 게임 창 위쪽에 출력 줄과 입력 줄을 개발 화면으로 그리는 화면 하나입니다(플랫폼 창을 띄우지 않는다. 언리얼 `UConsole` 이 뷰포트 캔버스에 그리는 자리). 그리기만 한다. 키보드는 `InputSubsystem` 의 콘솔 포커스로 받는다.
         * @details 화면은 게임 UI 스택 밖(`DevOverlayScreensSubsystem`)이라서 포커스 · 포인터 · 게임 입력을 받지 않는다. 줄 위젯은 처음 보일 때 정해진 수만큼 만들고 글만 바꾼다.
         */
        class DevConsoleOverlay final : public IDevConsoleView
        {
        public:
            explicit DevConsoleOverlay( DevOverlayScreensSubsystem& overlay )
                : _pOverlay{ &overlay }
                , _screen{}
            {
            }
            ~DevConsoleOverlay() override { setVisible( false ); }
            DevConsoleOverlay( const DevConsoleOverlay& )            = delete;
            DevConsoleOverlay& operator=( const DevConsoleOverlay& ) = delete;

            /** @brief 화면을 열거나 닫습니다. */
            void setVisible( bool bVisible ) override
            {
                if ( bVisible == _screen.isHeld() )
                    return;
                if ( bVisible )
                {
                    _screen = _pOverlay->open( DevConsoleScreen::create() );
                    return;
                }
                _screen.reset();
            }

            /** @brief 그릴 줄(위에서 아래로)을 넘깁니다. `_bError` 인 줄은 오류 색, 마지막 줄(입력 줄)은 입력 색으로 그립니다. */
            void present( const vector<DevConsoleLine>& listLine ) override
            {
                if ( UIScreen* pScreen = _screen.find() ) // 닫혔으면 아무것도 하지 않는다
                    static_cast<DevConsoleScreen*>( pScreen )->present( listLine );
            }

        private:
            DevOverlayScreensSubsystem* _pOverlay;
            DevOverlayOwnedScreen       _screen; ///< 개발 화면입니다(닫혀 있으면 무효).
        };

        /** @brief 감시 값 `App.AssertDialogInstalled` 입니다. 단언 대화상자가 설치돼 있으면 1 입니다. */
        [[nodiscard]] bool tryGetAssertDialogInstalled( const GameObjectManager* /*pManager*/, float64& outValue )
        {
#if defined( SW_DO_CHECKS )
            outValue = internal::AssertUtil::hasAssertDialog() ? 1.0 : 0.0;
#else
            outValue = 0.0;
#endif
            return true;
        }

#if defined( SW_DO_CHECKS ) && defined( SW_PLATFORM_WINDOWS )
        /** @brief 건 대화상자의 등록입니다. 프로세스 끝까지 쥔다(대화형 실행 한 번에 한 번 건다). 상수 초기화된다. */
        Subscription s_assertDialogRegistration{};
#endif

        /**
         * @class StartupFaultSwitchSubsystem
         * @brief 렌더러 실패 길을 보는 기동 스위치 둘을 엔진 렌더러 뒤에 겁니다: `-gv_deviceLostPolicy` 는 장치 분실 정책을 덮고, `-gv_crashTest=N` 은 일부러 죽는다(`CrashInjectionType`).
         * @details 엔진 렌더러(RHI 뒤)가 선 뒤라 백엔드 이름이 크래시 문맥에 들어가 있고, 덮은 정책은 설정 읽기(`EngineRenderer::onStartupFinished`)보다 이긴다.
         *          런타임 렌더러가 이 변수들을 읽지 않도록 개발 도구 클라이언트가 붙인다.
         */
        class StartupFaultSwitchSubsystem final : public Subsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "StartupFaultSwitch", MemoryTag::EngineMisc );
            static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;

            explicit StartupFaultSwitchSubsystem( IEngineRenderer& engineRenderer )
                : _engineRenderer{ engineRenderer }
            {
            }

            SubsystemInitResult initializeSubsystem() override
            {
                if ( gv_deviceLostPolicy != RHIDeviceLostPolicy::None )
                    _engineRenderer.overrideDeviceLostPolicy( gv_deviceLostPolicy );
                if ( gv_crashTest != 0 )
                    CrashInjector::crash( static_cast<CrashInjectionType>( static_cast<int32>( gv_crashTest ) ) );
                return SubsystemInitResult::Succeeded;
            }
            span<const utf8* const> getSubsystemDependencies() const override
            {
                static constexpr const utf8* kArrDependency[] = { EngineRendererSubsystem::kSubsystemName };
                return kArrDependency;
            }

        private:
            IEngineRenderer& _engineRenderer; // 소유하지 않는다 — 같은 기동 범위의 엔진 렌더러 단계가 든다
        };

        /**
         * @brief 개발 도구의 클라이언트 전용 부분입니다 — 셰이더 라이브 리로드(렌더러) · 시작 인자 사진(렌더러) · 디버그 HUD(런타임 UI) · 콘솔 오버레이(런타임 UI).
         * @details 세운 것은 기동 범위가 든다 — 이 객체의 상태는 단언 대화상자를 한 번 확인했는지뿐이다. 전용 서버는 이 소스를 짓지 않는다(`IDevToolsClientSubsystem`).
         */
        class DevToolsClientSubsystem final : public IDevToolsClientSubsystem
        {
        private:
            /**
             * @brief `-gv_meshLodForce` 를 활성 씬의 LOD 시스템에 맞춥니다 — 런타임 고정 창구(`MeshLODSubsystem::setForcedLOD`, 메시 미리보기 창이 쓰는 길)를 부른다.
             * @details 건 고정은 활성 씬의 LOD 시스템이 든다 — 그 칸을 거는 곳은 이 스위치뿐이라 "지난 프레임에 걸었나" 를 따로 두지 않고 -1 로 돌아오면 풀기만 한다(씬이 바뀌면 새 씬에 다시 건다).
             */
            static void applyMeshLODForce()
            {
                const int32              forcedLOD = gv_meshLodForce;
                GameObjectManager* const pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                MeshLODSubsystem& lodSystem = pManager->getSubsystem<MeshLODSubsystem>();
                const int32       wantedLOD = forcedLOD < 0 ? MeshLODSubsystem::kPickByScreenError : forcedLOD;
                if ( lodSystem.getForcedLOD() != wantedLOD )
                    lodSystem.setForcedLOD( wantedLOD );
            }

            /**
             * @brief `-gv_autoRenderScaleForce` · `-gv_thermalStatusForce` 를 주 렌더러의 패킷 빌더 뷰 설정(`RenderPacketViewSetup`)에 겁니다.
             *        0 · Unknown 으로 돌아오면 고정을 풀고, 렌더러가 없는 실행은 아무것도 하지 않는다.
             */
            static void applyAutoRenderScaleForce()
            {
                FrameRendererSubsystem* const pSubsystem = engine::EngineScopeUtil::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return;
                const float32          forced                                 = static_cast<float32>( gv_autoRenderScaleForce );
                RenderPacketViewSetup& viewSetup                              = pSubsystem->getPacketBuilder().getViewSetup();
                kDevToolsClientField<ForcedAutoRenderScale>.edit( viewSetup ) = forced > 0.0f ? forced : 0.0f;
                kDevToolsClientField<ForcedThermalStatus>.edit( viewSetup )   = gv_thermalStatusForce;
            }

#if defined( SW_PLATFORM_WINDOWS )
            /**
             * @brief 이전 성공 판이 없는 셰이더 컴파일 실패를 사용자에게 묻습니다(단언 창과 같은 MessageBoxW). 컴파일하던 스레드에서 뜬다.
             * @details 소유 창 없이 띄워 이 스레드가 창의 메시지를 돌린다. 컴파일은 워커에서 돌고 렌더 스레드는 잠금을 쥔 채 기다리지 않아 교착이 없다.
             */
            static ShaderCompileRetryAction showShaderCompileRetryDialog( const ShaderCompileDesc& desc, const string& errorMessage )
            {
                StringBuilder<constant::buffer::kMax8192> text;
                text.appendFormat( "Shader compile failed: %# (%#)\n\n%#\n\n"
                                   "Retry  - read the source again and compile (fix the file first)\nCancel - skip; passes that use this shader draw nothing",
                                   desc._source.c_str(), desc._entryPoint.c_str(), errorMessage.c_str() );
                const wstring wideText = StringUtil::utf8ToUTF16( text.c_str() );
                const int32   result   = MessageBoxW( nullptr, wideText.c_str(), L"SW Engine - Shader Compile Error", MB_RETRYCANCEL | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND );
                return result == IDRETRY ? ShaderCompileRetryAction::Retry : ShaderCompileRetryAction::Skip;
            }
#endif

#if defined( SW_DO_CHECKS ) && defined( SW_PLATFORM_WINDOWS )
            /**
             * @brief 단언을 사용자에게 묻습니다(대화형 에디터 실행의 단언 대화상자, 언리얼의 ensure 대화상자에 해당한다). 디버거가 붙어 있으면 묻지 않고 멈춥니다. 개발자가 그 위치를 직접 보려는 것이기 때문입니다.
             * @details 단언 한 번에 저장하지 않은 편집을 잃지 않게 사람이 지켜보는 실행에서만 건다. 무인 실행(`CommandLine::isAutomatedRun`)과 테스트는 기존처럼 멈춘다.
             */
            static internal::AssertAction showAssertDialog( const utf8* pExpression, const utf8* pMessage, source_location location )
            {
                if ( IsDebuggerPresent() != FALSE )
                    return internal::AssertAction::Break;
                StringBuilder<constant::buffer::kMax8192> text;
                text.appendFormat( "Assertion failed: %#\n%#\n\n%#(%#)\n\n"
                                   "Continue  - ignore this time\nTry Again - break into the debugger (or write a crash report)\nCancel    - ignore this assert for the rest of the run",
                                   pExpression, pMessage != nullptr ? pMessage : "", location.file_name(), location.line() );
                const wstring wideText = StringUtil::utf8ToUTF16( text.c_str() );
                const int32   result   = MessageBoxW( nullptr, wideText.c_str(), L"SW Engine - Assertion", MB_CANCELTRYCONTINUE | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND );
                switch ( result )
                {
                    case IDCONTINUE:
                        return internal::AssertAction::IgnoreOnce;
                    case IDCANCEL:
                        return internal::AssertAction::IgnoreAlways;
                    default:
                        return internal::AssertAction::Break;
                }
            }
#endif

            /** @brief 사람이 지켜보는 에디터 실행(`-EnableEditor` 이고 무인 실행이 아님)인지 봅니다. 단언 창과 셰이더 컴파일 실패 창이 같은 판정을 쓴다. */
            [[nodiscard]] static bool isInteractiveEditorRun( const CommandLine& commandLine )
            {
                return commandLine.isFlagGiven( EngineDevArguments::kEnableEditor ) && commandLine.isAutomatedRun() == false;
            }

            /** @brief 사람이 지켜보는 에디터 실행이면 단언 대화상자를 겁니다. Windows 검사 구성이 아니면 아무것도 하지 않습니다. 첫 프레임 끝에 한 번 부릅니다(`onFrameEnd`). */
            static void installAssertDialogForInteractiveRun( [[maybe_unused]] const CommandLine& commandLine )
            {
#if defined( SW_DO_CHECKS ) && defined( SW_PLATFORM_WINDOWS )
                // 다시 불려도(호스트 모듈을 다시 세움) 이미 건 주인이면 다시 걸지 않는다 — 대화상자 칸은 하나라 둘째 등록은 단언이다.
                if ( s_assertDialogRegistration.isActive() == false && isInteractiveEditorRun( commandLine ) )
                    s_assertDialogRegistration = internal::LowLevelObserverUtil::registerAssertDialog( &DevToolsClientSubsystem::showAssertDialog );
#endif
            }

            /**
             * @brief 사람이 지켜보는 에디터 실행(단언 창과 같은 판정)이면 셰이더 컴파일 실패의 다시 컴파일 창을 @p pShaderCache 에 겁니다. 아니면 빈 구독입니다.
             * @details 기동 단계를 세우는 자리에서 건다 — 첫 셰이더 컴파일(렌더러 기동)보다 먼저다. Linux 는 단언 창도 없어 Windows 만 건다.
             */
            static Subscription registerShaderCompileRetryDialog( const CommandLine* pCommandLine, ShaderCacheSubsystem* pShaderCache )
            {
                const bool bInteractive = pCommandLine != nullptr && isInteractiveEditorRun( *pCommandLine );
                if ( bInteractive == false || pShaderCache == nullptr )
                    return {};
#if defined( SW_PLATFORM_WINDOWS )
                return pShaderCache->subscribeCompileRetryDialog( &showShaderCompileRetryDialog );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
                return {}; // 단언 창처럼 OS 창이 없다 — 실패를 그대로 받는다
#else
    #error "Unsupported platform"
#endif
            }

        public:
            DevToolsClientSubsystem() noexcept
                : _bAssertDialogChecked{ SW_FALSE }
                , _reserved{ 0 }
            {
            }

            void addStartupSubsystems( SubsystemCollection& startup ) override
            {
                (void)startup.emplaceSubsystem<AudioDumpSubsystem>();         // `-gv_audioDumpPath` 의 쌓은 렌더
                (void)startup.emplaceSubsystem<AutomationScratchSubsystem>(); // 시나리오 사본을 끝까지 만든 횟수(세대 번호)
                // `-scenario` 실행의 사용자 데이터 뿌리를 자동화 폴더 아래로 정한다 — 호스트 서브시스템(게임 · 로컬 저장)가 뿌리를 읽기 전이다. 밖이면 기동을 멈춘다(종료 11).
                (void)startup.emplaceSubsystem<AutomationUserDataSubsystem>();
                // 셰이더 라이브 리로드는 렌더러가 있는 호스트만(렌더러를 끈 기동은 렌더 쪽이 nullptr).
                FrameRendererSubsystem* const pFrameRenderer = startup.find<FrameRendererSubsystem>();
                RenderThread* const           pRenderThread  = startup.find<RenderThread>();
                if ( pFrameRenderer != nullptr && pRenderThread != nullptr )
                {
                    (void)startup.emplaceSubsystem<ShaderHotReloadSubsystem>(
                        *pFrameRenderer, *pRenderThread, registerShaderCompileRetryDialog( ISubsystemLocator::findSubsystemFrom<CommandLine>( &startup ), startup.find<ShaderCacheSubsystem>() ) );
                    // `-gv_deviceLostPolicy` · `-gv_crashTest` — 엔진 렌더러가 선 기동만(렌더러를 끈 기동은 엔진 렌더러가 없다)
                    if ( EngineRendererSubsystem* const pEngineRenderer = startup.find<EngineRendererSubsystem>() )
                        (void)startup.emplaceSubsystem<StartupFaultSwitchSubsystem>( pEngineRenderer->getEngineRenderer() );
                    (void)startup.emplaceSubsystem<StartupCaptureSubsystem>();  // `-gv_screenshot` · `-gv_screenshotQuit` — 렌더 스레드의 실행 중 요청 창구로 찍는다
                    (void)startup.emplaceSubsystem<OverdrawMeasureSubsystem>(); // 개발 명령 `overdraw.measure` — 같은 창구로 찍어 겹침을 센다
                }
                // 디버그 HUD · 콘솔 뷰는 UI 스택 밖의 개발 화면이다 — UI 가 있는 실행만(개발 화면 목록이 HUD 보다 먼저 선다).
                if ( UISubsystem* const pUISystem = startup.find<UISubsystem>() )
                {
                    DevOverlayScreensSubsystem& overlay = startup.emplaceSubsystem<DevOverlayScreensSubsystem>( *pUISystem );
                    (void)startup.emplaceSubsystem<DebugHUDSubsystem>( *pUISystem, overlay, startup.find<UserSettingsSubsystem>() );
                    // 값마다의 기본 예산(`DevConfig.json:_debugHUDBudget`) — 못 읽으면 오류만 남는다(예산 없이 뜬다)
                    if ( DebugHUDRegistrySubsystem* const pRegistry = startup.find<DebugHUDRegistrySubsystem>() )
                        (void)DebugHUDSectionLines::applyDataBudgets( *pRegistry );
                }
            }

            void onAfterSceneTick( InputMap* pShellMap ) override
            {
                applyMeshLODForce();         // `-gv_meshLodForce` — 다음 프레임의 LOD 선택부터 든다
                applyAutoRenderScaleForce(); // `-gv_autoRenderScaleForce` · `-gv_thermalStatusForce` — 이번 프레임 패킷의 자동 렌더 배율부터 든다
                if ( DebugHUDSubsystem* const pDebugHUD = engine::EngineScopeUtil::findSubsystem<DebugHUDSubsystem>() )
                    pDebugHUD->update( pShellMap );
            }

            EngineFrameExit onFrameEnd() override
            {
                // 대화형 에디터 실행의 단언 대화상자는 첫 프레임 끝에 한 번 건다 — 모든 모듈(자동 실행을 알리는 에디터 자체 테스트 변수가 에디터 모듈에 있다)이 오른 뒤다.
                // 예전에는 App 이 개발 폴더(`App/Dev`)를 거쳐 걸었다 — 개발 기능이 스스로 붙는다(docs/agents/CppStyle.md "Build configuration switches" 셋째 줄).
                if ( _bAssertDialogChecked == SW_FALSE )
                {
                    _bAssertDialogChecked = SW_TRUE;
                    installAssertDialogForInteractiveRun( engine::EngineScopeUtil::getSubsystem<CommandLine>() );
                }
                // 셰이더 재컴파일 · 강제 리로드 단축키(`ReloadShaders`)는 재컴파일기가 선 실행만(`gv_shaderHotReload`). 단축키의 뜻은 재컴파일기를 가진 이쪽이 읽는다(디버그 키 맵은 입력 사실만 낸다).
                ShaderHotReloadSubsystem* const pShaderHotReload = engine::EngineScopeUtil::findSubsystem<ShaderHotReloadSubsystem>();
                if ( ShaderRecompiler* const pRecompiler = pShaderHotReload != nullptr ? pShaderHotReload->findShaderRecompiler() : nullptr )
                {
                    pRecompiler->update();
                    if ( engine::EngineScopeUtil::getSubsystem<DebugKeyActionsSubsystem>().wasActionTriggered( &DebugKeyActionNames::_pReloadShaders ) )
                    {
                        pRecompiler->queueReloadAll();
                        SW_LOG_INFO_ID( "DevTools.ForceShaderReload", "%#: force shader reload", DefaultInputActions::kReloadShaders );
                    }
                }
                // 시작 인자 사진(`-gv_screenshot`)의 차례 · 결과와 `-gv_screenshotQuit` 의 종료 — 렌더러가 있는 실행만 섰다.
                StartupCaptureSubsystem* const pStartupCapture = engine::EngineScopeUtil::findSubsystem<StartupCaptureSubsystem>();
                return pStartupCapture != nullptr ? pStartupCapture->update() : kEngineFrameRunning;
            }

            unique_ptr<IDevConsoleView> createConsoleView() override
            {
                DevOverlayScreensSubsystem* const pOverlay = engine::EngineScopeUtil::findSubsystem<DevOverlayScreensSubsystem>();
                return pOverlay != nullptr ? make_unique<DevConsoleOverlay>( *pOverlay ) : nullptr;
            }

            HostTaskResult runPortraitBake( Engine& engine, const CommandLine& commandLine ) override
            {
                string portraitList;
                if ( commandLine.tryGetArgument( DevToolsArguments::kRenderPortraits, portraitList ) == false || portraitList.empty() )
                    return HostTaskResult::NotRequested;
                int32        portraitSize = kDefaultPortraitSize;
                AbsolutePath portraitDir;
                commandLine.overrideIfGiven( DevToolsArguments::kPortraitSize, portraitSize );
                commandLine.overrideIfGiven( DevToolsArguments::kPortraitDir, portraitDir );
                // 굽기 판 · 스탬프가 없는 출력이라 버전 관리 트리에 쓰지 않는다(쓰면 원본처럼 커밋되고 원본이 바뀌어도 아무도 다시 굽지 않는다).
                if ( portraitDir.empty() == false && AssetPaths::isUnderSourceControl( portraitDir.str() ) )
                {
                    SW_LOG_ERROR_ID( "DevToolsModule.PortraitDirInContent", "-portrait-dir '%#' is inside the versioned content tree - portraits have no import stamp, write them under the Portraits output folder or a build folder", portraitDir.c_str() );
                    return HostTaskResult::Failed;
                }
                // 굽는 동안 스플래시를 남기지 않는다. 렌더러 없는 구성은 스플래시 단계가 없다.
                if ( SplashSubsystem* const pSplashHost = engine::EngineScopeUtil::findSubsystem<SplashSubsystem>() )
                    pSplashHost->getSplash().dismiss();
                // 스튜디오 씬 · 패킷은 이 스레드가, 그리기 · 읽기는 렌더 스레드가 명령으로 한다(`PortraitRenderer`). 하나라도 실패하면 실패다.
                RenderThread* const pRenderThread = engine.getRenderThread();
                if ( pRenderThread == nullptr || pRenderThread->isAttached() == false )
                {
                    SW_LOG_ERROR_ID( "DevToolsModule.PortraitBakeNeedsRender", "Portrait bake needs a render thread with a device (--render-portraits)" );
                    return HostTaskResult::Failed;
                }
                const bool bBaked = PortraitRenderer::renderPrefabList( *pRenderThread, engine::EngineScopeUtil::getSubsystem<SceneSubsystem>().getSceneEngineSubsystems(), portraitList, portraitDir,
                                                                        static_cast<uint32>( portraitSize ) ); // 범위 밖은 명령줄 범위 표가 거절했다
                return bBaked ? HostTaskResult::Finished : HostTaskResult::Failed;
            }

#if SW_WITH_DYNAMIC_MODULES
            unique_ptr<IHostModule> createEditorHostModule( IHostLoop& loop, Engine& engine, ModuleHotReloadManager& reloadManager ) override
            {
                return make_unique<EditorHostModule>( loop, engine, reloadManager );
            }
#endif

        private:
            /** @brief 초상화 한 변의 기본 픽셀 수입니다(`--portrait-size` 가 없을 때). */
            static constexpr int32 kDefaultPortraitSize = 256;

            uint8                  _bAssertDialogChecked : 1; ///< 단언 대화상자를 걸지 한 번 확인했다(`onFrameEnd`)
            [[maybe_unused]] uint8 _reserved             : 7;
        };

        DevToolsClientSubsystem                      s_devToolsClient;
        const IDevToolsClientSubsystem::AutoRegister s_devToolsClientAutoRegister{ &s_devToolsClient };
    } // namespace

    SW_AUTOMATION_WATCH( appAssertDialogInstalled, "App.AssertDialogInstalled", "1 when the interactive assert dialog is installed (editor runs a person watches; never in automated runs)",
                         &tryGetAssertDialogInstalled, Simulation );
} // namespace sw
