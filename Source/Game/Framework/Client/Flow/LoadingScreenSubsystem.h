/**
 * @file LoadingScreenSubsystem.h
 * @brief 씬을 비동기로 바꾸는 동안 맨 위 층(`Loading`)에 로딩 화면을 띄우고, 화면 페이드(`ScreenTransitionSubsystem::Fade`)의 알파를 전체 화면 검은 패널로 그립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"

#include "Game/Framework/Client/Flow/LoadingScreenViewModel.h"
#include "Game/Framework/Runtime/Base/Flow/ILoadingScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

namespace sw
{
    struct SaveGameLoadedEvent;
    struct SaveGameSavedEvent;
    struct SceneLoadCompletedEvent;

    class ScreenTransitionSubsystem;
    class UIScreen;
    class UISubsystem;

    /**
     * @class LoadingScreenSubsystem
     * @brief 로딩 화면과 화면 페이드를 그립니다. 언리얼 Lyra 의 `ULoadingScreenManager` 에 해당합니다.
     * @details 게임 인스턴스 서브시스템이다(`GameInstanceSubsystem::findSubsystem<LoadingScreenSubsystem>()`). `GameInstance` 가 매 프레임 `update` 한다.
     *          초기화(`onInitialize` 앞)에서 gamesettings 의 `_loadingScreen` 문서와 UI 시스템을 묶어, 첫 씬 요청이 로딩 화면을 띄울 수 있다.
     *          - 로딩 화면: `beginLoading` 이 Loading 층 화면(문서 `_documentPath`)을 연다. 이 화면은 입력을 막고 Back 으로 닫히지 않는다.
     *            `update` 는 로드가 끝났고 최소 표시 시간이 지났고 새 씬이 쓰는 PSO 가 다 섰으면 화면을 닫고 페이드 인을 시작한다.
     *            닫기 애니메이션 역할이며, 검은 화면에서 씬이 드러난다. 페이드는 입력을 막지 않는다.
     *            문서에 `Spinner` 가 있으면 돌리고, `Tip` 이 있으면 팁 하나를 넣는다. 팁 키는 `findStringByText` 로 문자열을 찾는다(없으면 원문 그대로).
     *            진행률은 부르는 쪽이 넘긴다(`update` 의 `loadProgress` — 씬 매니저의 프리로드 진행 `SceneSubsystem::tryGetLoadProgress`). 문서에 `Progress` 슬라이더가 있으면
     *            값이 있을 때 보이고(입력은 받지 않는다) 없으면 접는다.
     *            팁 목록은 gamesettings 의 `_loadingTips` 파일(`loadTipsFromAsset`)이 채운다.
     *          - 화면 효과: `ScreenTransitionSubsystem::Fade::getOverlayAlpha` 가 0 보다 크면 Overlay 층(입력 없음, 로딩 화면 아래)에 페이드 판 문서(`EngineDefaultAssets::_uiScreenFade`)를 띄우고
     *            효과(`ScreenEffectDef`)대로 불투명도나 덮은 너비를 그 비율로 둔다. 0 이 되면 닫는다.
     *          - 실패 알림: 게임 이동 씬 로드가 실패하면(`SceneLoadCompletedEvent` — 앞 씬에 남는다) 엔진 확인 대화 상자로 알리고 다시 시도할지 묻는다. 뒤 요청에 밀린 로드는
     *            실패가 아니라 알리지 않고, 그 뒤 로드가 서면 떠 있던 알림을 닫는다. 저장 · 불러오기의 실패(`SaveGameSavedEvent` · `SaveGameLoadedEvent`)도 같은 대화 상자로 알리고
     *            같은 슬롯으로 다시 시도한다(까닭이 씬 로드 실패면 그 알림 하나만 둔다).
     *          UI 시스템이 없으면(전용 서버, 헤드리스) 아무것도 하지 않는다. 게임 스레드에서만 써야 한다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API LoadingScreenSubsystem final : public GameInstanceSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 로딩 화면
        SW_SUBSYSTEM_NAME( "LoadingScreenSubsystem", MemoryTag::Game );
        /** @brief gamesettings 의 로딩 문서와 UI 시스템을 묶습니다. UI 시스템이 없으면(전용 서버) 아무것도 띄우지 않습니다. */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief UI 시스템을 풉니다(연 화면을 닫는다). */
        void shutdownSubsystem() override;

        /** @brief 문서에서 이 이름의 위젯을 돌립니다. 속도는 초당 라디안이며 3π/2 는 270° 입니다. */
        static constexpr float32 kSpinnerRadiansPerSecond = MathUtil::kPi * 1.5f;
        /** @brief 로딩 문서에서 돌릴 위젯의 이름입니다. */
        static constexpr const utf8* kSpinnerWidgetName = "Spinner";

        /** @brief `loadTipsFromAsset` 의 XML 문자열 버전이며 테스트가 씁니다. */
        [[nodiscard]] static bool loadTipsFromDetachedText( string_view xmlText, string_view sourceName, vector<string>& outListTip );

        LoadingScreenSubsystem();
        ~LoadingScreenSubsystem() override;
        LoadingScreenSubsystem( const LoadingScreenSubsystem& )            = delete;
        LoadingScreenSubsystem& operator=( const LoadingScreenSubsystem& ) = delete;

        UISubsystem* getUISubsystem() const { return _pUISubsystem; }

        /** @brief 게임 인스턴스의 씬 흐름이 받는 창구(`ILoadingScreen`)입니다. 컨트롤러가 그 인터페이스를 함께 상속하지 않는다(다중 상속 금지 — 린트 `cpp-style`). */
        ILoadingScreen& getLoadingScreen() { return _loadingScreenPort; }

        /** @brief 로딩 화면이 떠 있으면 true 입니다. */
        bool isShowing() const;
        /** @brief 이번 로딩에서 화면이 떠 있던 시간(초)입니다. */
        float32 getShownSeconds() const { return _shownSeconds; }
        /** @brief 저장 · 불러오기 실패를 알리는 대화 상자가 떠 있으면 true 입니다. */
        bool isShowingSaveFailure() const;
        /** @brief 페이드 패널 화면을 반환합니다. 없으면 nullptr 이며, 페이드 알파가 0 이면 닫혀 있습니다. */
        UIScreen* findFadeScreen() const;
        /** @brief 지금 고른 팁 키입니다. 없으면 빈 글입니다. */
        const string& getCurrentTip() const { return _currentTip; }

    private:
        /** @brief 로딩 화면의 겉모습과 시간 설정입니다. `GameInstance` 가 gamesettings 로 채웁니다. */
        struct Settings
        {
            DataPath       _documentPath{};                                 ///< 로딩 화면 문서(Loading 층 — 문서의 `UIScreenDef`). 기준은 gamesettings 의 `_loadingScreen` 이고, 칸이 없으면(`isSet()` 거짓) 로딩 화면을 띄우지 않는다
            vector<string> _listTip{};                                      ///< 팁 글의 현지화 키(원문). 열 때마다 하나를 고른다. 비면 팁 영역을 접는다
            Duration       _minimum{ Duration::fromSeconds( 0.5 ) };        ///< 최소 표시 시간. 빠른 로드에서 한 프레임만 깜박이지 않게 한다
            uint32         _tipSeed{ DeterministicRandom32::kDefaultSeed }; ///< 팁 고르기 시드. 같은 시드면 같은 순서다
        };

        /** @brief 로딩 화면 · 페이드 화면 · 실패 알림을 닫습니다. */
        void closeScreens();
        /** @brief 화면을 띄울 수 있는 UI 시스템이 걸려 있으면 true 입니다. */
        bool isUIReady() const;
        /** @brief 씬 로드가 끝났습니다 — 실패면 알리고, 성공이면 앞선 실패의 알림을 닫습니다. */
        void onSceneLoadCompleted( const SceneLoadCompletedEvent& event );
        /** @brief 저장이 끝났습니다 — 실패면 알리고(다시 저장), 성공이면 앞선 실패의 알림을 닫습니다. */
        void onSaveGameSaved( const SaveGameSavedEvent& event );
        /** @brief 불러오기가 끝났습니다 — 실패면 알리고(다시 불러오기), 성공이면 앞선 실패의 알림을 닫습니다. */
        void onSaveGameLoaded( const SaveGameLoadedEvent& event );
        /** @brief 화면을 덮는 판을 덮은 비율 · 효과에 맞춥니다. 비율이 0 이면 닫고, 0 보다 크면 열어 색과 불투명도(`Fade`) · 덮은 너비(`Wipe`)를 맞춥니다. */
        void syncFadeOverlay( const ScreenTransitionSubsystem& transition );
        /** @brief 팁을 하나 골라 뷰모델에 넣습니다(문서의 `{bind:_tip}`). 목록이 비면 팁을 접습니다. */
        void applyTip();
        /** @brief 쓸 UI 시스템을 정합니다. 이전 UI 시스템의 화면은 닫으며, nullptr 이면 아무것도 띄우지 않습니다. 테스트는 자기 것을 넘깁니다. */
        void linkUISystem( UISubsystem* pUISystem );
        /** @brief 설정을 바꿉니다. 팁 시드를 다시 겁니다. */
        void setSettings( const Settings& settings );
        /** @brief gamesettings 가 로딩 화면 문서를 적었으면 true 입니다(`ILoadingScreen`). */
        [[nodiscard]] bool hasLoadingScreenDocument() const { return _settings._documentPath.isSet(); }
        /**
         * @brief 팁 목록 파일(`<LoadingTips><Tip text="원문"/>…</LoadingTips>`)을 읽어 @p outListTip 을 채웁니다(먼저 비운다). 파일을 못 읽거나 `text` 가 빈 팁이 있으면 오류를 남기고 false 입니다.
         * @details 글은 지역화 원문이다 — 글 위젯이 그릴 때 지금 문화권의 글로 푼다. 수집은 현지화 프로젝트의 `assetRules`(`files`·`attribute="text"`·`elements`)로 한다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool loadTipsFromAsset( const AssetID& assetID, vector<string>& outListTip );
        /** @brief 로딩을 시작합니다. 로딩 화면을 열고(이미 열려 있으면 그대로 둡니다) 표시 시간을 0 부터 셉니다. 연 화면이 없으면(문서 오류) false 입니다. */
        FUNCTION( TestCallable )
        bool beginLoading();
        /**
         * @brief 한 프레임을 넘깁니다.
         * @param bLoading 아직 로드 중이면 true 이다. 씬 로드 요청이 남았거나 씬 매니저가 전환 중일 때이다.
         * @param loadProgress 로드 진행(0~1)입니다. 모르면 비웁니다 — 진행 슬라이더(`Progress`)를 접는다.
         * @param transition 그릴 화면 페이드를 쥔 전환 관리자이다. 로딩 화면을 닫을 때 밝히기를 청한다(`fadeInFromBlack`). 페이드를 진행시키는 것(`ScreenTransitionSubsystem::Fade::update`)은 주인(전환 관리자)의 일이다.
         */
        FUNCTION( TestCallable )
        void update( float32 deltaSeconds, bool bLoading, optional<float32> loadProgress, ScreenTransitionSubsystem& transition );
        /** @brief 지금 띄운 로딩 화면을 반환합니다. 없으면 nullptr 이며, 포인터는 그 호출 안에서만 씁니다. */
        FUNCTION( TestCallable )
        UIScreen* findLoadingScreen() const;
        /** @brief 씬 로드 실패를 알리는 대화 상자가 떠 있으면 true 입니다. */
        FUNCTION( TestCallable )
        bool isShowingLoadFailure() const;

    private:
        /** @class LoadingScreenProxy @brief `ILoadingScreen` 을 컨트롤러의 같은 이름 함수로 넘깁니다(수명은 컨트롤러와 같다). */
        class LoadingScreenProxy final : public ILoadingScreen
        {
        public:
            explicit LoadingScreenProxy( LoadingScreenSubsystem& owner )
                : _owner{ owner }
            {
            }

            [[nodiscard]] bool hasLoadingScreenDocument() const override { return _owner.hasLoadingScreenDocument(); }
            bool               beginLoading() override { return _owner.beginLoading(); }
            [[nodiscard]] bool isShowing() const override { return _owner.isShowing(); }
            void               update( float32 deltaSeconds, bool bLoading, optional<float32> loadProgress, ScreenTransitionSubsystem& transition ) override { _owner.update( deltaSeconds, bLoading, loadProgress, transition ); }

        private:
            LoadingScreenSubsystem& _owner;
        };

    private:
        LoadingScreenProxy     _loadingScreenPort;
        Settings               _settings;
        string                 _currentTip;
        UISubsystem*           _pUISubsystem;
        LoadingScreenViewModel _viewModel; ///< 로딩 화면 문서가 읽는 진행 · 팁 — 화면보다 먼저 선언해 화면이 먼저 닫힌다
        UIOwnedScreen          _loadingScreen;
        UIOwnedScreen          _fadeScreen;
        UIOwnedScreen          _loadFailureDialog;
        UIOwnedScreen          _saveFailureDialog;
        float32                _shownSeconds;
        uint32                 _loadedFrameCount; ///< 로드가 끝난 뒤 지난 프레임 수 — 새 씬을 그린 프레임의 PSO 상태가 올 때까지 화면을 닫지 않는다
        Subscription           _sceneLoadSubscription;
        Subscription           _saveSavedSubscription;
        Subscription           _saveLoadedSubscription;
        DeterministicRandom32  _tipRandom; ///< 팁 고르기 난수(`setSettings` 가 시드를 다시 설정한다)
        float32                _spinnerAngle;
    };
} // namespace sw
