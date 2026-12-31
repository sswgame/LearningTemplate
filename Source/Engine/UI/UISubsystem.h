/**
 * @file UISubsystem.h
 * @brief 런타임 UI 의 엔진 서비스입니다. 기동과 갱신 순서를 맡고, 화면 스택 · 문서 묶음 · 입력 라우터 · 그리기 상태를 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/UI/Input/UIActionGlyphSource.h"
#include "Engine/UI/Interface/IEngineUI.h"
#include "Engine/UI/Layout/UIScaleSettings.h"
#include "Engine/UI/Render/UICanvasPaintState.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FontSubsystem;
    class InputSubsystem;
    class InputMap;
    class LocalizationSubsystem;
    class TextLayoutEngine;
    class IUILayerVisibility;
    class UIInputRouter; ///< 소유 포인터로만 든다(UIInputRouter.h 는 입력 장치 · 포커스 · 포인터 헤더를 끌어와 헤더 포함 상한을 넘는다)
    class UIScreen;
    class UIScreenStack;
    class UserSettingsSubsystem;
    struct EngineDefaultAssets;
    struct UILayoutContext;         ///< `makeLayoutContext` 의 반환 형식으로만 쓴다(UILayoutPass.h 를 들이면 헤더 포함 상한을 넘는다)
    struct UIPaintContext;          ///< `makePaintContext` 의 반환 형식으로만 쓴다(위와 같다)
    enum class UIInputMode : uint8; ///< 정의는 UIInputRouter.h

    /** @brief UI 갱신(`UISubsystem::update`)의 정해진 자리에서 도는 UI 서비스의 함수 칸입니다. 인자는 실제 프레임 시간입니다 — 정지 메뉴 아래서도 흐르며, 게임과 같이 서야 하는 서비스(자막)는 정지 여부를 따로 받습니다. */
    using UIUpdateDelegate = MulticastDelegate<void( RealSeconds unscaledDeltaTime )>;
    /** @brief 렌더 패킷이 렌더 텍스처에 그릴 캔버스를 모을 때 도는 함수 칸입니다. 받은 목록 끝에 자기 대상을 덧붙입니다. */
    using UICanvasTargetDelegate = MulticastDelegate<void( vector<CanvasTargetDrawList>& inoutListTarget )>;

    /**
     * @class UISubsystem
     * @brief 런타임 UI 의 엔진 서비스입니다(`engine::EngineScopeUtil::getSubsystem<UISubsystem>()`, 게임은 `GameInstanceSubsystem::findSubsystem<UISubsystem>()`).
     * @details 언리얼의 `FSlateApplication` 과 CommonUI 의 `UCommonUIActionRouter` 에 해당한다.
     *          틱은 둘로 나뉜다. `processInput` 은 입력 갱신 직후, 게임 틱 앞에서 돌아서 UI 가 처리한 입력을 폰이 보지 못하게 한다.
     *          `update` 는 게임 틱 뒤, 렌더 패킷 앞에서 돌며 이번 프레임의 게임 상태로 애니메이션, 바인딩, 스타일, 레이아웃, 그리기를 순서대로 처리한다.
     *          엔진에서는 서브시스템 `UI`(Client 대상)입니다 — 배율 규칙 · 메뉴를 팩 설정(`PackEngineSettings`)이 가리키는 데이터로 정하고
     *          문서 · 스타일 시트 캐시(서브시스템 `UIDocuments`)의 다시 읽기 알림을 받으며, Dev 에서는 디버그 HUD 를 붙입니다(`initializeSubsystem`).
     *
     *          액션 입력: UI 는 키와 버튼을 직접 보지 않고 자기 입력 맵(`EngineDefaultAssets::_uiInputMap`, 레이어 `UI`, 활성 화면이 있을 때만 켠다)의
     *          액션(`UI.Navigate*`, `UI.Accept`, `UI.Back`, `UI.FocusNext` 등)을 받아 활성 화면의 포커스 경로로 보낸다.
     *          UI 가 사용한 액션의 물리 입력은 뗄 때까지 소비된 입력이다(`isActionConsumed`). 플레이어 컨트롤러가 의도를 만들 때 이것만 확인하면 되므로,
     *          패드 A 로 메뉴를 눌러도 점프하지 않는다. 위젯이 처리한 마우스 버튼도 소비된다.
     *          입력 방식(포인터 또는 탐색)은 이번 프레임에 마지막으로 쓴 장치로 정한다. 텍스트 입력 위젯이 포커스를 가지면
     *          키보드 포커스 `UI` 를 잡는다. 그동안 게임은 키를 보지 못하고, UI 액션은 Back 과 Tab 만 받는다.
     *
     *          이 클래스에 남는 것은 기동과 프레임 순서다(순서는 `processInput` 과 `beginUpdate` 본문이 기준이다). 게임 스레드에서만 호출한다.
     *          소유한 부품: 화면의 수명 · 활성 화면 · 게임 정지 · 레이어 숨김 `UIScreenStack`(`getScreenStack`), 문서로 화면을 짓고 다시 읽기 · 테마 알림에 화면을 다시 맞추는 `UIScreenDocuments`(`getScreenDocuments`),
     *          입력 라우팅 `UIInputRouter`(포인터 · 포커스 · 소비는 화면 트리를 따라 간다 — `getInputRouter`, 포커스를 함께 옮기는 `setInputMode`.
     *          언리얼이 헤더에서 `TUniquePtr` 와 전방 선언으로 끊듯 소유 포인터로 들어, 이 헤더를 포함하는 쪽이 입력 장치 · 포커스 헤더를 끌어오지 않는다),
     *          그리기 목록과 재사용 판정 상태 `UICanvasPaintState`(스택을 칠한 결과다 — `getPaintState`).
     *          따로 선 서브시스템(값 멤버가 아니다, `engine::EngineScopeUtil::getSubsystem<T>()`): 이 시스템이 의존하는 것: 클립보드 `UIClipboardSubsystem` · 전역 명령 표 `UIGlobalCommandRegistrySubsystem` ·
     *          문서 묶음이 받는 문서 · 스타일 시트 캐시 `UIDocumentCacheSubsystem` · 테마 `UIThemeSubsystem`.
     *          이 시스템에 의존하고 UI 갱신 칸(`onPointerProcessed` · `onUpdateBeforeScreens` · `onUpdateAfterScreens` · `onUpdateBeforeLayout` · `onUpdateAfterLayout`)에 거는 것 —
     *          알림 `UINotificationSubsystem` · 자막 `UISubtitleSubsystem` · 툴팁 `UITooltipSubsystem` · 접근성 `UIAccessibilitySubsystem` ·
     *          위젯 컴포넌트(화면 마커 · World 위젯) `UIWidgetComponentSubsystem` · 에디터의 오프스크린 화면 `UIOffscreenScreensSubsystem`(칠한 캔버스는 `onCollectCanvasTargets`).
     */
    REFLECT( DevReflect )
    class SW_API UISubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 화면
        UISubsystem();
        ~UISubsystem() override;
        UISubsystem( const UISubsystem& )            = delete;
        UISubsystem& operator=( const UISubsystem& ) = delete;

        bool isInitialized() const;

        // Subsystem — 기동 단계 `UI`. 배율 규칙 · UI 행동 맵을 못 읽으면 데이터 오류라 기동 실패다(테마 목록은 서브시스템 `UIThemes` 가 읽는다).
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "UI", MemoryTag::UI );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*         findGameInstanceStateName() const override;
        /** @brief 입력(행동 · 포인터)을 읽고 글꼴로 측정한다. UI 배율 · 글자 크기는 사용자 설정이다. */
        span<const utf8* const> getSubsystemDependencies() const override;
        /**
         * @brief 애니메이션, 바인딩, 스타일, 레이아웃, 그리기를 순서대로 처리합니다(게임 틱 뒤). @p viewport 는 이번 프레임에 UI 를 그릴 화면입니다.
         * @details 스타일과 레이아웃은 화면 트리마다 `UITreeUpdate::update` 로 돌린다. 화면마다 뷰포트(UI 단위) 전체가 루트 사각형이다.
         *          포인터 위치는 다음 `processInput` 이 이 뷰포트의 배율로 UI 단위로 바꾼다. `beginUpdate` 뒤 `completePaint` 와 같다.
         */
        void update( RealSeconds unscaledDeltaTime, const UIViewport& viewport );
        /** @brief 띄운 그리기를 기다립니다. 띄운 것이 없으면 아무 일도 하지 않습니다. 화면 UI 밖에서 글리프 캐시를 쓰기 전에(캔버스 겹치기 · 아틀라스 올리기) 부릅니다. */
        void completePaint();

        // --- 화면 스택 ---------------------------------------------------------------
        /**
         * @brief 화면 스택입니다 — 화면 찾기, 활성 화면, 메뉴 깊이, 숨긴 레이어. 띄운 그리기를 기다린 뒤 내준다(받은 쪽이 화면 트리를 고칠 수 있다).
         * @details 상수로만 내준다. 화면을 올리는 길은 `pushScreen` · `openScreen`, 닫는 길은 화면을 소유한 값(`UIOwnedScreen`)과 화면 자신(`UIScreen::close`)이다. 그리기 태스크 안에서는 부르지 않는다(자기를 기다려 멈춘다).
         */
        const UIScreenStack& getScreenStack() const
        {
            _paintState.waitPaint();
            return *_screens;
        }
        /** @brief 화면의 스타일을 맞춰 해당 레이어의 맨 위에 올립니다. 활성 화면이 바뀌면 포커스를 옮깁니다(탐색 방식이면 기본 포커스 — 가상 목록의 줄처럼 배치에서 생기는 위젯은 첫 배치 뒤에). */
        UIScreenHandle pushScreen( unique_ptr<UIScreen> screen );

        // --- 문서 ---------------------------------------------------------------
        /**
         * @brief UI 문서 @p documentPath 를 C++ 화면 클래스 @p ScreenType(제 클래스가 없는 문서는 `UIScreen`)으로 생성해 올립니다. 생성자는 `( const UIScreenDef&, unique_ptr<Widget> )` 형태입니다.
         * @details 문서의 `UIScreenDef` 로 만들며, 바인딩 식은 화면이 보관합니다(`UIScreen::getBindings`).
         * @return 읽지 못하거나 생성할 수 없으면(모르는 타입, 속성, 값) 무효 핸들이며, 오류(파일, 줄)를 로그에 남깁니다.
         */
        template <typename ScreenType>
        [[nodiscard]] UIScreenHandle openScreen( string_view documentPath )
        {
            return openScreen<ScreenType>( documentPath, []( ScreenType& )
            { return true; } );
        }
        /**
         * @brief @p ScreenType 화면을 만들고, 올리기 전에 @p prepare( 화면 ) 을 부릅니다 — 코드가 위젯을 짓는 화면(가방 칸 · 상품 줄)은 여기서 짓는다(언리얼 CommonUI `PushWidget` 의 올리기 전 람다 자리).
         * @details 올리는 순간 탐색 방식이면 기본 포커스가 선다 — 그때 기본 포커스 위젯이 아직 없으면 첫 위젯으로 튄다(가방이 `Slot0` 대신 `Sort`). @p prepare 가 false 면 올리지 않고 무효 핸들이다.
         *          문서 경로 · 바인딩은 @p prepare 앞에 기록한다(짓기 오류 글이 `getDocumentPath` 를 싣는다). 올리기 전이라 @p prepare 안에서 `getUISubsystem` 은 nullptr 이다.
         */
        template <typename ScreenType, typename PrepareFunc>
        [[nodiscard]] UIScreenHandle openScreen( string_view documentPath, PrepareFunc&& prepare )
        {
            unique_ptr<ScreenType> screen = _documents->createScreen<ScreenType>( documentPath );
            if ( screen == nullptr || prepare( *screen ) == false )
                return kInvalidUIScreenHandle;
            return pushScreen( std::move( screen ) );
        }
        /**
         * @brief 나눠 지은 내용 @p content(`UIScreenBuild::takeContent`)를 @p ScreenType 화면으로 올립니다. 문서 경로를 받는 판과 결과가 같습니다.
         * @details 플레이 시작의 HUD 처럼 위젯 트리를 한 프레임에 다 만들 수 없는 화면이 쓴다. 짓기는 `UIScreenBuild` 가 조각으로 한다.
         */
        template <typename ScreenType>
        [[nodiscard]] UIScreenHandle openScreen( UIScreenContent&& content )
        {
            return pushScreen( _documents->createScreen<ScreenType>( std::move( content ) ) );
        }

        // --- 엔진 기본 메뉴(옵션, 일시정지) ---------------------------------------------------
        /**
         * @brief 엔진 UI 문서 경로(행 견본 · 확인 창 · 알림 · 자막 · 디버그 HUD — `_ui*` 칸)가 든 엔진 기본 에셋 표입니다. 팩이 덮어쓰는 메뉴(옵션 · 일시정지)는 따로 받는다.
         * @details `initialize` 가 엔진 서비스의 표를 든다. 그 전에 부르면 단언한다(코드에 기본 경로가 없다).
         */
        const EngineDefaultAssets& getEngineDefaultAssets() const
        {
            SW_ASSERT( _pEngineDefaultAssets != nullptr && "UISubsystem::getEngineDefaultAssets: 기동 전이다" );
            return *_pEngineDefaultAssets;
        }
        /** @brief 옵션 메뉴 문서입니다. 기동 단계 `UI` 가 팩 설정의 `_uiOptionsMenu`(필수)로 정한다. */
        const string& getOptionsMenuDocument() const { return _optionsMenuDocument; }
        /** @brief 설정 출처입니다. `setUserSettings` 로 받은 것(기동이 엔진 서비스를 넘긴다)이고, 받지 않았으면 nullptr 입니다. 옵션 메뉴와 설정 바인딩이 씁니다. */
        UserSettingsSubsystem* findUserSettings() const;

        // --- 문서 묶음 ---------------------------------------------------------------
        /**
         * @brief 문서로 화면을 짓고 다시 짓는 묶음입니다(`UIScreenDocuments` — 스택 밖 화면 · 변형 태그 · 다시 읽기 알림 · 테마).
         * @details 오프스크린 화면(`UIOffscreenScreensSubsystem`)이 스택 밖 화면을 짓고 다시 짓는 데 쓴다. 문서 · 스타일 시트의 파일 변화는 에디터의 파일 감시가
         *          캐시 다시 읽기로 이어 준다(`EditorAssetType` 표의 `kAnyCacheHoldingPath`). 에디터 없이 띄운 App 은 파일을 고쳐도 반영되지 않는다.
         */
        UIScreenDocuments& getScreenDocuments() { return *_documents; }

        // --- 화면 스택 위의 UI 서비스 -------------------------------------------------------
        /**
         * @brief 화면 틱 앞에서 도는 UI 서비스의 칸입니다(자막 `UISubtitleSubsystem` · 툴팁 `UITooltipSubsystem`). 인자는 실제 프레임 시간입니다.
         * @details 화면 스택 위에서 자기 화면을 여닫는 서비스는 이 시스템의 값 멤버가 아니라 서브시스템이다(UI 에 의존 — `engine::EngineScopeUtil::getSubsystem<UINotificationSubsystem>()` 처럼
         *          찾는다). 기동에서 이 칸에 걸고 종료에서 푼다 — 언리얼 Slate 의 `OnPreTick` · Godot `SceneTree.process_frame` 신호와 같은 자리다.
         *          화면 그리기를 막은 동안(`isOnScreenSuppressed`)에도 불린다 — 포인터를 보는 서비스(툴팁)는 스스로 거른다.
         */
        UIUpdateDelegate& onUpdateBeforeScreens() { return _onUpdateBeforeScreens; }
        /** @brief 화면 틱 뒤에서 도는 UI 서비스의 칸입니다(알림 `UINotificationSubsystem` — 이번 프레임에 화면이 올린 알림까지 본다). */
        UIUpdateDelegate& onUpdateAfterScreens() { return _onUpdateAfterScreens; }
        /**
         * @brief 화면 트리의 스타일 · 레이아웃 앞에서 도는 UI 서비스의 칸입니다(위젯 컴포넌트 `UIWidgetComponentSubsystem` 의 화면 마커 투영 — 같은 프레임에 배치된다).
         * @details 게임 틱과 트랜스폼 적용 뒤의 월드 점을 이번 뷰포트(`getViewport`)로 투영하는 자리다. 화면 그리기를 막은 동안에도 불린다.
         */
        UIUpdateDelegate& onUpdateBeforeLayout() { return _onUpdateBeforeLayout; }
        /**
         * @brief 레이아웃 뒤, 화면 스택 그리기를 띄우기 앞에서 도는 UI 서비스의 칸입니다(위젯 컴포넌트의 앵커 · World 위젯, 오프스크린 화면 `UIOffscreenScreensSubsystem` — 이번 프레임의 레이아웃 · 그리기 컨텍스트로 자기 화면을 그린다).
         * @details 화면 그리기를 막은 동안(`isOnScreenSuppressed`)에도 불린다 — 스택 밖 화면은 계속 그린다. 여기서 화면을 올리면 이번 프레임에는 배치되지 않는다. 언리얼 Slate `OnPostTick` 자리다.
         */
        UIUpdateDelegate& onUpdateAfterLayout() { return _onUpdateAfterLayout; }
        /**
         * @brief 입력 처리(`processInput`)에서 화면 위젯의 포인터를 보낸 뒤에 도는 칸입니다(위젯 컴포넌트 서비스 — 화면 위젯 아래가 아닌 마우스 이벤트를 월드 광선으로).
         * @details 이번 프레임의 포인터 이벤트는 `getInputRouter().getFramePointerEvents()` 다. 화면 그리기를 막은 동안(`isOnScreenSuppressed`)에는 포인터를 보내지 않으므로 이 칸도 불리지 않는다.
         */
        UIUpdateDelegate& onPointerProcessed() { return _onPointerProcessed; }
        /** @brief 화면 스택 밖에서 칠한 렌더 텍스처 캔버스를 이번 렌더 패킷에 넣는 칸입니다(에디터 UI 미리보기 `UIOffscreenScreensSubsystem`). 렌더 패킷을 지을 때마다 불린다. */
        UICanvasTargetDelegate& onCollectCanvasTargets() { return _onCollectCanvasTargets; }

        // --- 게임 쪽이 묻는 것 -----------------------------------------------------------
        /** @brief 일시정지 메뉴 문서가 있으면 true 입니다. 있으면 화면이 없을 때 UI 맵의 일시정지 액션을 켭니다(`UIInputRouter::syncInputLayers`). */
        bool hasPauseMenu() const { return _pauseMenuDocument.empty() == false; }
        bool isOnScreenSuppressed() const { return _bOnScreenSuppressed == SW_TRUE; }
        /**
         * @brief 이 시스템이 공개하는 창구들입니다. 기동이 이 멤버를 그 타입으로 건다(`SubsystemCollection::exposeMember`). 시스템이 창구 인터페이스를 함께 상속하지 않는다(다중 상속 금지, 린트 `cpp-style`).
         * @details `IInputCaptureQuery` 는 게임 코드의 입력 판정, `IUILayerVisibility` 는 레이어 숨김 요청(화면 스택이 구현한다), `IEngineUI` 는 엔진 루프의 프레임 단계다.
         */
        IInputCaptureQuery& getInputCaptureQuery() { return _inputCaptureQuery; }
        IUILayerVisibility& getUILayerVisibility();
        IEngineUI&          getEngineUI() { return _engineUI; }
        /**
         * @brief UI 입력 라우터입니다 — 포커스, 포인터, 소비된 입력(`isActionConsumed` · `consumeAction` · `getConsumption`), UI 액션 맵, 입력 방식.
         * @details 플레이어 컨트롤러가 의도를 만들 때 `getInputRouter().isActionConsumed( map, action )` 만 확인하면 된다. 입력 방식을 바꾸는 일은 화면 포커스를 함께
         *          옮기므로 `setInputMode` 가 맡는다.
         */
        UIInputRouter& getInputRouter()
        {
            _paintState.waitPaint(); // 그리기가 포커스를 읽는다
            return *_input;
        }
        const UIInputRouter& getInputRouter() const { return *_input; }

        // --- 입력 방식 ---------------------------------------------------------------------
        /** @brief 입력 방식을 바꿉니다. 탐색으로 바뀌는 순간 활성 화면에 포커스가 없으면 기본 포커스로 옮깁니다. */
        void setInputMode( UIInputMode mode );

        InputSubsystem* getInputSubsystem() const;
        /** @brief 액션 글리프가 바뀔 때마다 오르는 번호입니다(입력 장치 종류 · 키 재배치). 글리프를 코드로 쓰는 화면이 바뀐 때만 다시 쓰려고 견줍니다. */
        uint32            getGlyphRevision() const { return _glyphRevision; }
        const UIViewport& getViewport() const { return _viewport; }

        /** @brief 해상도에서 배율을 구하는 규칙입니다. 기동 단계 `UI` 가 팩 설정 `_uiScaleSettings`(필수)로 정합니다. */
        const UIScaleSettings& getScaleSettings() const { return _scaleSettings; }
        /**
         * @brief 지금 뷰포트(`update` 가 받은 것), gv_uiTextScale, 텍스트 측정, 문화권 방향으로 레이아웃 컨텍스트를 만듭니다(`UITreeUpdate::update` 에 넘깁니다).
         * @details 흐름 방향을 정하지 않은 루트는 문화권의 쓰기 방향(`UILayoutPass::getCultureDirection`)을 따른다. 문화권이 바뀌면 다음 순회에서 트리를 다시 배치한다.
         */
        UILayoutContext makeLayoutContext() const;
        /** @brief 레이아웃 컨텍스트(`makeLayoutContext`)에 글리프 캐시, 프레임 번호, 순회 스크래치를 더한 그리기 컨텍스트를 만듭니다. 띄운 그리기를 기다리고, 프레임의 글리프 래스터화 예산을 겁니다. */
        UIPaintContext makePaintContext() const;
        /**
         * @brief 이번 프레임에 화면 스택을 칠한 결과입니다 — 그리기 목록(`getCanvas`, 물리 픽셀, 대상 크기는 뷰포트의 물리 크기)과 내용 번호(`getCanvasRevision`),
         *        글리프 예산으로 미룬 글리프 수(`getDeferredGlyphCount`).
         * @details 화면을 그리기 순서(레이어, 쌓인 순서)로 이어 붙이면서 화면마다 위젯 그리기 캐시를 연결하고, 탐색 입력 방식이면 포커스 테두리를 그 화면 위에 덧그린다.
         *          `Engine` 가 렌더 패킷의 주 출력 캔버스에 싣고, 자동화 감시 값 `UI.DeferredGlyphs` 가 읽는다.
         */
        const UICanvasPaintState& getPaintState() const { return _paintState; }

    private:
        friend class UIOwnedScreen; ///< 연 화면을 스택에 맡긴다(`UIScreenStack::ownScreen`)

        /**
         * @brief 바인딩 단계입니다. 텍스트 버전(현지화)이 바뀌었으면 글꼴 대체 연쇄를 비우고(위젯에는 트리마다의 레이아웃이 알린다),
         *        화면마다 바인딩 집합을 돌립니다. 연결되지 않았으면 연결하고, 바뀐 소스의 필드만 씁니다. 텍스트 버전이 바뀌면 형식 바인딩도 다시 평가합니다.
         */
        void updateBindings();
        /** @brief 입력 장치 종류나 키 바인딩이 바뀌었으면 글리프 번호를 올립니다 — 트리마다의 레이아웃이 위젯에 알립니다(액션 태그가 있는 텍스트를 다시 배치합니다). */
        void refreshInputGlyphs();
        /** @brief 지금 문화권 출처입니다. `setLocalization` 으로 받은 것(기동이 엔진 서비스를 넘긴다)이고, 받지 않았으면 nullptr 입니다. */
        const LocalizationSubsystem* findLocalization() const;
        /** @brief 등록된 화면 스위치(`UIScreenSwitches`, 견본 · 벤치 · 옵션 메뉴 등)를 순서대로 돌려 개발 스위치에 맞게 화면을 열고 닫습니다. */
        void syncScreenSwitches();
        /**
         * @brief 뷰포트에서 화면 등급(`screen`: compact · regular)과 방향(`orientation`)을 정해 에셋 태그로 올립니다. 바뀐 프레임에만 올리고, 그 태그를 쓴 문서는 다시 읽힌다.
         * @details 좁은 화면 재배치는 데이터다(문서의 `_when` 변형) — 코드가 배치를 고르지 않는다. 규칙은 `UIScaleSettings::makeScreenTags` 한 곳이다(에디터 미리보기도 같은 함수).
         *          Android 의 smallestWidth 자원 한정자 · 유니티 Device Simulator 의 방향과 같은 자리다(기억).
         */
        void syncScreenTags( const UIViewport& viewport );
        /** @brief 입력을 UI 이벤트로 처리합니다(게임 틱 앞). 순서는 뗀 입력 해제, UI 맵 갱신, 입력 방식 결정, 포인터, 액션, 텍스트 포커스, 닫기 요청 적용입니다. */
        void processInput( RealSeconds unscaledDeltaTime );
        // 엔진 루프가 UI 헤더 없이 부르는 프레임 단계다(`IEngineUI` — `getEngineUI`). 서지 않았으면 아무 일도 하지 않는다.
        void updateFrame( const EngineUIFrame& frame );
        void setOptionsMenuDocument( string_view documentPath ) { _optionsMenuDocument = documentPath; }
        /**
         * @brief 일시정지 메뉴 문서를 지정합니다. 비우면(기본) 일시정지 메뉴가 없습니다.
         * @details 지정하면 화면이 없을 때 UI 맵의 `UI.Pause`(Esc, 패드 Start)가 `PauseMenuScreen` 을 엽니다. 그 입력은 UI 가 소비하므로 게임 액션(마우스 잠금 토글 등)은 보지 못한다.
         */
        void setPauseMenuDocument( string_view documentPath );
        void setScaleSettings( const UIScaleSettings& settings )
        {
            _scaleSettings        = settings;
            _bScreenTagInputKnown = SW_FALSE; // 태그를 가르는 경계(`_compactMaxWidth`)가 바뀌었을 수 있다
        }

        /**
         * @brief 문화권 출처를 정합니다. 기동(`initializeSubsystem`)이 엔진 서비스를 넘기고, 테스트는 자기 것을 넘겨 전역 문화권을 건드리지 않게 합니다.
         * @details nullptr 이면 문화권이 없다(기본 문화권 · 원문). 전역 표로 물러나 찾지 않는다.
         */
        void setLocalization( const LocalizationSubsystem* pLocalization ) { _pLocalization = pLocalization; }
        /** @brief 설정 바인딩(`{setting:id}`)의 출처를 정합니다. 기동이 엔진 서비스를 넘기고 테스트는 자기 것을 넘깁니다. nullptr 이면 설정 바인딩이 없습니다. 화면 바인딩은 다시 연결됩니다. */
        void setUserSettings( UserSettingsSubsystem* pSettings );
        /**
         * @brief 입력을 연결하고 시작합니다.
         * @param inputManager 액션과 포인터를 읽는 입력입니다(테스트는 자기 것을 넘깁니다).
         * @param pFontSubsystem 텍스트 측정과 그리기가 쓰는 글꼴입니다(레이아웃부터 사용). 없으면 텍스트 위젯의 크기가 0 입니다.
         * @param uiInputMapPath UI 액션 맵 에셋(`engine/input/actions/ui.input.xml`)입니다. 비우면 UI 액션이 없습니다(포인터만 동작).
         * @return 액션 맵을 지정했는데 읽지 못하면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initialize( InputSubsystem& inputManager, FontSubsystem* pFontSubsystem, const AssetID& assetID = {} );
        /** @brief 화면을 모두 즉시 닫고 입력을 놓습니다. 걸어 둔 게임 정지 요청도 해제합니다. */
        FUNCTION( TestCallable )
        void shutdown();
        /**
         * @brief 레이아웃까지 처리하고 그리기를 태스크로 띄웁니다(워커가 없으면 그 자리에서 칠한다). 게임 콜백(화면 틱 · 바인딩 · 마커 · `onUpdateAfterLayout`)은 띄우기 전에 부른 스레드에서 돕니다.
         * @details 그리기가 도는 동안 화면 트리 · 글리프 캐시 · 그리기 목록은 그리기의 것이다. 그동안 도는 일은 씬 패킷 짓기다. 화면 · 그리기 결과를 내주거나 고치는 함수는 스스로 기다린다.
         */
        FUNCTION( TestCallable )
        void beginUpdate( RealSeconds unscaledDeltaTime, const UIViewport& viewport );
        /**
         * @brief 화면(로딩, HUD, 메뉴) 그리기와 포인터 입력을 막거나 해제합니다. 화면 상태(스택, 포커스)는 그대로이고, 오프스크린 미리보기는 계속 그립니다.
         * @details 게임 update 가 돌지 않는 동안(에디터 멈춤, Simulate) 호스트가 켠다. 그 화면을 닫을 게임 코드가 돌지 않으므로, 그리면 편집 화면을 덮은 채 남기 때문이다
         *          (언리얼 에디터 뷰포트도 PIE 전에는 UMG 위젯이 없다).
         */
        FUNCTION( TestCallable )
        void setOnScreenSuppressed( bool bSuppressed ) { _bOnScreenSuppressed = bSuppressed ? SW_TRUE : SW_FALSE; }
        /**
         * @brief 물리 화면 크기로 이번 프레임의 UI 뷰포트를 만듭니다. 배율은 규칙 × gv_uiScale(설정이 켜면 × 창 배율)이고, 안전 영역은 gv_uiSafeZone 입니다.
         * @param contentScale 창의 OS 배율입니다(`GenericWindow::getContentScale`).
         */
        FUNCTION( TestCallable )
        UIViewport computeViewport( const float2& physicalSize, float32 contentScale, const float4& platformSafeInsets ) const;

    private:
        /** @class InputCaptureQuery @brief `IInputCaptureQuery` 를 화면 스택과 입력 라우터에 물어 답합니다(수명은 시스템과 같다). */
        class InputCaptureQuery final : public IInputCaptureQuery
        {
        public:
            explicit InputCaptureQuery( const UISubsystem& owner )
                : _owner{ owner }
            {
            }

            // 서지 않은 시스템(전용 서버)은 모두 false 다.
            [[nodiscard]] bool isGameInputCaptured() const override;
            [[nodiscard]] bool isActionCaptured( const InputMap& inputMap, const hashed_string& action ) const override;
            [[nodiscard]] bool shouldShowCursor() const override;

        private:
            const UISubsystem& _owner;
        };

        /** @class EngineUI @brief `IEngineUI` 를 시스템의 같은 이름 함수로 넘깁니다(수명은 시스템과 같다). */
        class EngineUI final : public IEngineUI
        {
        public:
            explicit EngineUI( UISubsystem& owner )
                : _owner{ owner }
            {
            }

            void processFrameInput( RealSeconds unscaledDeltaTime ) override
            {
                if ( _owner.isInitialized() )
                    _owner.processInput( unscaledDeltaTime );
            }
            void updateFrame( const EngineUIFrame& frame ) override { _owner.updateFrame( frame ); }
            void completeFrame() override { _owner.completePaint(); }
            void setOnScreenSuppressed( bool bSuppressed ) override { _owner.setOnScreenSuppressed( bSuppressed ); }

        private:
            UISubsystem& _owner;
        };

        /** @struct SwitchScreen @brief 화면 스위치 하나가 연 화면입니다. 스위치 이름(등록할 때의 이름 사본)으로 찾아, 모듈이 다시 올라와도 같은 화면을 이어 갑니다. */
        struct SwitchScreen
        {
            string         _name{};
            UIScreenHandle _screen{ kInvalidUIScreenHandle };
        };

        InputCaptureQuery             _inputCaptureQuery;           ///< 공개 창구(`getInputCaptureQuery`)
        EngineUI                      _engineUI;                    ///< 공개 창구(`getEngineUI`)
        unique_ptr<UIScreenStack>     _screens;                     ///< 화면 스택(`getScreenStack`). 생성자가 만들고 소멸까지 바뀌지 않는다.
        unique_ptr<UIScreenDocuments> _documents;                   ///< 문서 묶음(`getScreenDocuments`). `initialize` 가 캐시 · 테마에 걸고 `shutdown` 이 놓는다.
        Subscription                  _uiKeyBindingRegistration;    ///< UI 행동 맵의 키 바인딩 대상 구독(`UserSettingsSubsystem::addKeyBindingInputMap`)
        Subscription                  _moduleUnloadingSubscription; ///< 모듈 내림 알림 구독(`initializeSubsystem` 이 걸고 `shutdownSubsystem` 이 놓는다)
        UIUpdateDelegate              _onUpdateBeforeScreens;       ///< 화면 틱 앞의 UI 서비스(자막 · 툴팁)
        UIUpdateDelegate              _onUpdateAfterScreens;        ///< 화면 틱 뒤의 UI 서비스(알림)
        UIUpdateDelegate              _onUpdateBeforeLayout;        ///< 레이아웃 앞의 UI 서비스(화면 마커)
        UIUpdateDelegate              _onUpdateAfterLayout;         ///< 레이아웃 뒤 · 그리기 앞의 UI 서비스(화면 마커 앵커 · World 위젯 · 오프스크린 화면)
        UIUpdateDelegate              _onPointerProcessed;          ///< 포인터 처리 뒤의 UI 서비스(World 위젯 광선)
        UICanvasTargetDelegate        _onCollectCanvasTargets;      ///< 화면 스택 밖 화면의 렌더 텍스처 캔버스(에디터 UI 미리보기)
        UIActionGlyphSource           _actionGlyphs;                ///< 입력 관리자와 UI 맵에서 가져오는 글리프 출처입니다(초기화 때 채웁니다).
        unique_ptr<UIInputRouter>     _input;                       ///< 포커스, 포인터, 소비된 입력, UI 액션 맵, 입력 방식입니다. 생성자가 만들고 소멸까지 바뀌지 않는다.
        FontSubsystem*                _pFontSubsystem;
        const LocalizationSubsystem*  _pLocalization; ///< 문화권 출처입니다(기동이 엔진 서비스를 넘긴다, nullptr 이면 없음).
        UserSettingsSubsystem*        _pUserSettings; ///< 설정 바인딩 출처입니다(기동이 엔진 서비스를 넘긴다, nullptr 이면 없음).
        unique_ptr<TextLayoutEngine>  _textLayout;
        UIScaleSettings               _scaleSettings;
        UIViewport                    _viewport;
        uint32                        _textRevision;             ///< 마지막 바인딩 단계가 본 텍스트 버전입니다.
        AssetTagSet                   _screenTags;               ///< 마지막으로 올린 화면 태그(`syncScreenTags`). 아직 없으면 빈 집합
        float4                        _screenTagInput;           ///< `_screenTags` 를 가른 뷰포트 값(물리 너비 · UI 크기 · 창 배율). 같으면 태그를 다시 만들지 않는다(`_bScreenTagInputKnown`)
        UICanvasPaintState            _paintState;               ///< 그리기 목록과 띄운 그리기, 재사용 판정 상태입니다.
        vector<SwitchScreen>          _listSwitchScreen;         ///< 화면 스위치(`UIScreenSwitches`)마다 연 화면입니다(이름으로 찾습니다).
        const EngineDefaultAssets*    _pEngineDefaultAssets;     ///< 엔진 UI 문서 경로가 든 엔진 서비스의 표입니다(`initialize` 가 든다).
        string                        _optionsMenuDocument;      ///< 옵션 메뉴 문서입니다.
        string                        _pauseMenuDocument;        ///< 일시정지 메뉴 문서입니다(비면 일시정지 메뉴가 없습니다).
        uint32                        _converterRevision;        ///< 마지막 바인딩 단계가 본 변환기 표 번호입니다(`UIBindingConverterRegistry::getList().getGeneration()`).
        uint32                        _glyphRevision;            ///< 액션 글리프가 바뀔 때마다 오르는 번호입니다(입력 장치 종류 · 키 재배치).
        uint32                        _glyphBindingRevision;     ///< 마지막으로 본 게임 · UI 입력 맵의 바인딩 번호 합입니다.
        InputGlyphStyle               _glyphStyle;               ///< 마지막으로 본 입력 장치 종류입니다(`refreshInputGlyphs`).
        uint8                         _bTextRevisionKnown   : 1; ///< `_textRevision` 을 한 번 읽었는지 나타냅니다.
        uint8                         _bGlyphStyleKnown     : 1; ///< `_glyphStyle` 을 한 번 읽었는지 나타냅니다.
        uint8                         _bOnScreenSuppressed  : 1; ///< 화면 그리기와 포인터 입력을 막는지 나타냅니다(`setOnScreenSuppressed`).
        uint8                         _bScreenTagInputKnown : 1; ///< `_screenTagInput` 이 지금 규칙(`_scaleSettings`)으로 태그를 올린 값인지 나타냅니다.

        SW_SUBSYSTEM_SLOT( UISubsystem, Required, GameVisible );
    };
} // namespace sw
