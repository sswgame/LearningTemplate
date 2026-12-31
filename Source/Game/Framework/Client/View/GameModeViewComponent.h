/**
 * @file GameModeViewComponent.h
 * @brief 같은 오브젝트의 디렉터(`GameModeComponent`)를 보이고 입력을 명령으로 넘기는 클라이언트 컴포넌트의 베이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <tuple>
#include <type_traits>

namespace sw
{
    class CameraDirectorComponent;
    struct ControlIntent;
    class GameInputView;
    class GameModeComponent;
    class GameModeViewComponent;
    class GameObject;
    class GameObjectHandle;
    class GameObjectManager;
    class InputSubsystem;
    class MeshComponent;
    class PrefabPool;
    struct AbsolutePosition;
    struct TypeInfo;
    class UIViewModel;

    /**
     * @class GameModeInput
     * @brief 뷰가 명령을 만들 때 읽는 입력입니다 — 액션 질의(`GameInputView` 와 같은 이름 · 같은 뜻)와, 포인터를 읽을 장치 · 오브젝트 매니저 · 로컬 사용자 번호입니다. 부르는 동안만 유효합니다.
     * @details 액션 답은 모두 의도 하나(`ControlIntent`, 폰 의도와 같은 형식 · 같은 양자화)에 적고 거기서 읽어 돌려준다. 답의 원천은 실제 입력(`GameInputView`)이거나
     *          재생 중인 기록의 그 틱 의도다. 디렉터 명령은 이 답으로만 만들어지므로 의도를 리플레이 `Intent` 덩이에 실으면 재생이 같은 틱에 같은 명령을 낸다
     *          (언리얼 데모는 입력 RPC 를, 락스텝 게임은 틱에 묶은 명령 큐를 싣는다. 여기는 뷰마다 명령 형식이 달라 그 앞의 답을 싣는다).
     *          의도 칸은 한 번의 입력 함수 안에서 처음 읽은 차례로 정한다: 같은 상태 · 같은 앞선 답이면 뷰 코드가 같은 차례로 읽으므로 기록과 재생이 같은 칸을 고른다.
     *          칸 수: 발동(`wasActionTriggered` · `wasActionPressed`) `ControlIntent::kTriggerIndexCount`, 누름(`isActionDown` · `isUserPresent`) 32, 2D 축은 첫째가 이동 칸 나머지가 값 칸 둘, 1D 축은 값 칸 하나(값 칸 5).
     *          한 틱에 참인 발동은 `ControlIntent::kMaxTriggers` 까지다. 넘는 칸 · 발동은 누르지 않은 것으로 답한다(실제 플레이와 재생이 같은 답).
     *          포인터도 같은 길이다(`tryGetCursorPoint`). 뷰는 장치를 받지 않으므로 재생 중에 실제 마우스를 읽을 길이 없다.
     */
    class SW_GAME_API GameModeInput final
    {
    public:
        /** @brief 실제 입력 @p live 의 답을 @p outIntent 에 적으며 답합니다. @p outIntent 는 비워 넘긴다. */
        GameModeInput( const GameInputView& live, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser );
        /** @brief 기록한 의도 @p recorded 의 답을 @p outIntent 에 옮겨 적으며 답합니다(재생). */
        GameModeInput( const ControlIntent& recorded, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser );

        bool   wasActionTriggered( const hashed_string& action ) const;
        bool   wasActionPressed( const hashed_string& action ) const;
        bool   isActionDown( const hashed_string& action ) const;
        float2 getVector2D( const hashed_string& action ) const;
        /**
         * @brief 이 사용자가 입력을 낼 장치를 쥐었으면 true 입니다(`InputUsers::isConnected`). 패드가 끊긴 사람의 자리를 봇에게 넘기는 뷰가 읽습니다.
         * @details 액션 답처럼 의도(누름 칸 하나)에 적고 거기서 읽어, 재생도 같은 틱에 자리를 넘긴다.
         */
        bool isUserPresent() const;

        /**
         * @brief 일시정지 · 빠르게 · 느리게 액션이 발동했으면 디렉터의 `submitTimeInput` 으로 넘깁니다(읽는 차례는 이 순서로 고정이라 기록과 재생이 같은 칸을 읽는다). 거절은 디렉터가 알린다.
         * @tparam TDirector `bool submitTimeInput( GameSpeedCommand )` 를 가진 디렉터
         */
        template <class TDirector>
        void submitSpeedActions( TDirector& director, const GameSpeedActions& actions ) const
        {
            if ( wasActionTriggered( actions._pause ) )
                (void)director.submitTimeInput( GameSpeedCommand::TogglePause );
            if ( wasActionTriggered( actions._faster ) )
                (void)director.submitTimeInput( GameSpeedCommand::Faster );
            if ( wasActionTriggered( actions._slower ) )
                (void)director.submitTimeInput( GameSpeedCommand::Slower );
        }

        /**
         * @brief 포인터 아래 땅(카메라 @p pRig 기준 높이 0 평면)의 월드 절대 점을 @p outPoint 에 적습니다. 가리킨 땅이 없으면 false 입니다.
         * @details 답은 의도의 커서 점(`ControlIntent::_cursorPoint`)에 적고 거기서 읽는다. 재생은 기록한 점을 답하고 카메라 · 장치를 보지 않는다
         *          (재생 때 카메라는 실제 입력으로 움직여 같은 화면 자리가 다른 땅을 가리킨다). 한 입력 함수 안에서 처음 읽은 답을 다시 준다.
         */
        bool tryGetCursorPoint( const CameraDirectorComponent* pRig, float3& outPoint ) const;
        /**
         * @brief 카메라 디렉터가 없는 고정 카메라 판의 겨눔 포인터입니다. @p cameraObject 카메라의 지금 시점으로 씬 원점을 지나는 법선 @p planeNormal 의 평면을 가리킵니다
         *        (위에서 보는 판은 `float3::Up`, 옆에서 보는 판은 `float3::UnitZ`). 카메라가 없으면 false 입니다. 기록 · 재생 규칙은 같습니다.
         * @details 게임패드를 쓰는 동안은 포인터가 없다(가상 커서를 켠 판은 있다) — 손을 뗀 마우스 자리로 겨누지 않는다.
         */
        bool               tryGetCursorPoint( const GameObjectHandle& cameraObject, const float3& planeNormal, float3& outPoint ) const;
        GameObjectManager& getManager() const { return _manager; }
        uint32             getLocalUser() const { return _localUser; }

    private:
        ENUM()
        enum class Query : uint8
        {
            Triggered,
            Pressed,
            Down,
            Axis1D,
            Vector2D,
            Present, ///< 사용자가 장치를 쥐었나(액션 없음)
        };
        /** @brief 이번 입력 함수에서 읽은 질의 하나가 앉은 의도 칸입니다. */
        struct Slot
        {
            hashed_string _action;
            Query         _query{};
            uint8         _index{ 0 }; ///< 발동 · 누름은 버튼 번호, 축은 첫 값 칸(2D 의 `kMoveSlot` 은 이동 칸)
        };
        static constexpr uint8 kMoveSlot = 0xFF;

        /** @brief 두 공개 생성자가 넘기는 몸통입니다. @p pLive · @p pRecorded 중 하나만 있다. */
        GameModeInput( const GameInputView* pLive, const ControlIntent* pRecorded, ControlIntent& outIntent, const InputSubsystem* pDevices, GameObjectManager& manager, uint32 localUser );
        /** @brief @p action 의 @p query 칸을 찾거나 새로 앉혀 그 답을 적습니다. 칸이 모자라거나 @p action 이 비었으면(이 판에 없는 입력) nullptr 입니다. */
        const Slot* getOrAssignSlot( const hashed_string& action, Query query ) const;
        /** @brief `tryGetCursorPoint` 두 가지의 몸통입니다. @p findGround 는 화면 점(0..1)이 가리키는 땅을 씬 로컬 점으로 답합니다. */
        template <typename FN>
        bool tryProjectCursor( const FN& findGround, float3& outPoint ) const;
        /** @brief 값 칸 @p index(0 은 위아래, 1~ 는 아날로그)입니다. */
        static float32& findValueSlot( ControlIntent& intent, uint8 index );
        static float32  readValueSlot( const ControlIntent& intent, uint8 index );

    private:
        const GameInputView*  _pLive;     ///< 실제 입력(재생이면 nullptr)
        const ControlIntent*  _pRecorded; ///< 재생할 의도(실제 입력이면 nullptr)
        ControlIntent&        _outIntent; ///< 답을 적는 의도(기록에 넣을 값)
        const InputSubsystem* _pDevices;  ///< 포인터 · 장치 연결을 읽는 실제 장치(재생 · 테스트면 쓰지 않는다)
        GameObjectManager&    _manager;
        // 질의 함수가 const 라(뷰의 입력 함수가 const 참조로 받는다) 답을 적는 칸은 mutable 이다. 값은 이 입력 함수 한 번 동안만 산다.
        mutable vector<Slot> _listSlot;
        mutable uint8        _buttonCount;
        mutable uint8        _eventCount;
        mutable uint8        _valueCount;
        mutable uint8        _bMoveUsed   : 1;
        mutable uint8        _bCursorRead : 1;
        uint32               _localUser;
    };

    /** @brief 입력 함수를 부르는 사람입니다. */
    ENUM()
    enum class GameModeInputUser : uint8
    {
        Primary,   ///< 첫 사람의 입력 맵 한 번
        EachLocal, ///< 로컬 사용자마다 그 사람의 입력 맵으로 한 번씩(`GameModeInput::getLocalUser`)
    };

    /**
     * @struct GameModeViewBinding
     * @brief 뷰의 갱신 · 입력 함수와 디렉터 형식을 잇습니다. `of<&뷰::갱신, &뷰::입력>()` 한 줄이 디렉터 형식을 함수 인자에서 정해, 다른 형식의 디렉터로 부를 수 없다.
     * @details 갱신은 `void ( GameObjectManager&, 디렉터& )`, 입력은 `void ( const GameModeInput&, 디렉터& )` 다. 디렉터는 const 여도 된다.
     */
    struct GameModeViewBinding
    {
        using FindFunction   = GameModeComponent* ( * )( GameObject& );
        using UpdateFunction = void ( * )( GameModeViewComponent&, GameObjectManager&, GameModeComponent& );
        using InputFunction  = void ( * )( GameModeViewComponent&, const GameModeInput&, GameModeComponent& );

        FindFunction      _pFind;
        UpdateFunction    _pUpdate;
        InputFunction     _pInput; ///< 입력을 받지 않는 뷰면 nullptr
        GameModeInputUser _inputUser;

        template <auto Update>
        static constexpr GameModeViewBinding of()
        {
            return GameModeViewBinding{ &findOwned<Update>, &callUpdate<Update>, nullptr, GameModeInputUser::Primary };
        }
        template <auto Update, auto Input>
        static constexpr GameModeViewBinding of( GameModeInputUser inputUser = GameModeInputUser::Primary )
        {
            static_assert( std::is_same_v<std::remove_const_t<typename Traits<decltype( Update )>::GameMode>, std::remove_const_t<typename Traits<decltype( Input )>::GameMode>>,
                           "the update and the input of one view take the same game mode" );
            return GameModeViewBinding{ &findOwned<Update>, &callUpdate<Update>, &callInput<Input>, inputUser };
        }

    private:
        template <typename T>
        struct Traits;
        template <typename TView, typename TArgument, typename TGameMode>
        struct Traits<void ( TView::* )( TArgument&, TGameMode& )>
        {
            using View     = TView;
            using GameMode = TGameMode;
        };
        template <typename TView, typename TArgument, typename TGameMode>
        struct Traits<void ( TView::* )( TArgument&, TGameMode& ) const> : Traits<void ( TView::* )( TArgument&, TGameMode& )>
        {
        };

        /** @brief 한 오브젝트에 디렉터가 여럿일 수 있다 — 함수가 받는 형식의 것을 찾는다(오브젝트 형식은 의존 이름이라 이 헤더가 오브젝트를 include 하지 않는다). */
        template <auto Update, typename TObject = GameObject>
        static GameModeComponent* findOwned( GameObject& object )
        {
            return static_cast<TObject&>( object ).template getComponent<std::remove_const_t<typename Traits<decltype( Update )>::GameMode>>();
        }
        template <auto Update>
        static void callUpdate( GameModeViewComponent& view, GameObjectManager& manager, GameModeComponent& gameMode )
        {
            using T = Traits<decltype( Update )>;
            ( static_cast<typename T::View&>( view ).*Update )( manager, static_cast<typename T::GameMode&>( gameMode ) );
        }
        template <auto Input>
        static void callInput( GameModeViewComponent& view, const GameModeInput& input, GameModeComponent& gameMode )
        {
            using T = Traits<decltype( Input )>;
            ( static_cast<typename T::View&>( view ).*Input )( input, static_cast<typename T::GameMode&>( gameMode ) );
        }
    };

    /**
     * @class GameModeViewComponent
     * @brief 디렉터 하나를 보이는 클라이언트 컴포넌트의 공통 몫입니다 — 디렉터 찾기 · 열린 판에서만 갱신 · 틱 뒤 게임 스레드 · 입력 거르기를 맡습니다.
     * @details 디렉터는 같은 오브젝트에 먼저 붙인다. 등록에서 찾아 핸들로 들고, 없으면 플레이가 시작될 때 오류 하나를 남긴다(편집 중에는 컴포넌트를 하나씩 더하는 동안 비어 있다).
     *          파생은 판이 열린 동안만 불리는 갱신 함수 하나와 입력 함수 하나를 적는다(`GameModeViewBinding`) — 열렸는지 · 시간이 흐르는지 · 메뉴가 입력을 먹었는지를 파생이 다시 묻지 않는다.
     *          `PostUpdate` 라 디렉터 걸음 뒤에 돌아, 넘긴 입력은 다음 걸음이 쓰고 모습은 이번 걸음의 결과를 보인다(언리얼 PlayerController 입력 → 다음 폰 이동과 같은 한 프레임).
     *          디렉터의 명령과 읽기 API 만 쓰고 규칙을 직접 고치지 않는다.
     */
    REFLECT( Abstract, Category = "Framework", DisplayName = "Game Mode View", Tooltip = "Base of the client components that show the game mode on the same object and send it input commands" )
    class SW_GAME_API GameModeViewComponent : public Component
    {
    public:
        /**
         * @struct Batch
         * @brief 뷰에 스스로 등록한 모습 묶음(`PrefabViewPool` · `PrefabViewPoolSet`) 하나입니다. 베이스가 형식을 모른 채 비우기 · 끄기 · 지우기를 부른다.
         */
        struct Batch
        {
            void* _pBatch;
            void ( *_pBegin )( void* );
            void ( *_pEnd )( void*, GameObjectManager& );
            void ( *_pDestroy )( void*, GameObjectManager& );

            /** @brief `begin()` · `end( manager )` · `destroyAll( manager )` 를 가진 묶음 @p batch 의 줄입니다. 묶음은 뷰의 멤버라 뷰보다 먼저 사라지지 않는다. */
            template <typename TBatch>
            static Batch of( TBatch& batch )
            {
                return Batch{ &batch, []( void* pBatch )
                { static_cast<TBatch*>( pBatch )->begin(); },
                              []( void* pBatch, GameObjectManager& manager )
                { static_cast<TBatch*>( pBatch )->end( manager ); },
                              []( void* pBatch, GameObjectManager& manager )
                { static_cast<TBatch*>( pBatch )->destroyAll( manager ); } };
            }
        };

        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        ~GameModeViewComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /**
         * @brief `destroyViews` 로 세운 모습을 걷고 HUD 뷰모델을 지운 뒤 플레이를 끝냅니다.
         * @details 파생이 이것을 재정의해 걷기를 따로 하면 갈래마다 걷는 자리가 갈렸다. 그래서 final 로 막고 끝낼 일은 모두 `destroyViews` 하나로 받는다.
         */
        void onEndPlay() final;
        /**
         * @brief 이 뷰의 디렉터입니다(판이 열렸는지는 보지 않는다). 없으면 nullptr 입니다. 갱신 함수 밖(감시 값 · 진단)에서 씁니다.
         * @details 공개 읽기다. 감시 값 · HUD 섹션은 개발 기능 DLL 에 있어 파생 멤버가 될 수 없다(언리얼 GameplayDebugger 카테고리도 액터의 공개 읽기만 쓴다).
         */
        const GameModeComponent* findGameMode( const GameObjectManager& manager ) const;
        /**
         * @brief 모습 묶음을 이 뷰에 등록합니다. 뷰를 받는 묶음 생성자(`PrefabViewPool{ *this }`)가 부르므로 파생은 부르지 않는다.
         * @details 등록한 묶음은 플레이가 끝날 때 베이스가 지우고, 묶음 목록 없는 `drawFrame` 이 프레임마다 비우고 끈다 — 묶음 하나를 더할 때 멤버 선언 밖에 적을 곳이 없다.
         */
        void registerViewBatch( const Batch& batch ) { _listViewBatch.push_back( batch ); }
        /**
         * @brief 이번 프레임에 뷰 오브젝트를 하나 더 세워도 되면 true 입니다. 여럿을 세우는 루프는 스폰마다 앞에서 묻고, false 면 멈췄다가 다음 갱신에 이어 세웁니다.
         * @details 프레임마다 새로 채운 스폰 예산(`_spawnBudgetMicroseconds`)을 이 뷰의 모든 스폰이 나눠 쓴다. 첫 물음은 늘 true 라 하나가 예산보다 길어도 프레임마다 하나는 선다.
         *          결정적 실행과 리플레이 기록 · 재생 중에는 늘 true 다. `PrefabViewPool` 은 스스로 묻고, `SimulationViewSync::flush` 에는 `getSpawnBudget` 을 넘긴다.
         */
        [[nodiscard]] bool tryStartSpawn();
        /** @brief 풀 @p pool 에서 하나 꺼내도 되면 true 입니다. 쉬는 인스턴스를 켜는 일은 예산을 묻지 않고, 새로 만들 때만 위의 예산을 묻습니다. `PrefabPool::acquire` 를 도는 뷰는 꺼내기마다 앞에서 부릅니다. */
        [[nodiscard]] bool tryStartSpawn( const PrefabPool& pool );

    protected:
        explicit GameModeViewComponent( GameObject& owner, const GameModeViewBinding& binding );

        /**
         * @brief 플레이가 끝날 때 이 뷰가 세운 것(표지 · 음악 · 손으로 세운 오브젝트)을 걷고 다음 플레이가 다시 세우도록 장부를 비웁니다. 세운 것이 없는 뷰는 재정의하지 않는다.
         * @details 오브젝트의 매니저는 붙을 때 정해져 끝날 때까지 바뀌지 않으므로 끝내기(`Component::dispatchEndPlay`)에서는 늘 있다. 등록한 모습 묶음(`registerViewBatch`)과 HUD 뷰모델은 베이스가 지운다(`onEndPlay`).
         */
        virtual void destroyViews( GameObjectManager& /*manager*/ ) {}

        /** @brief 갱신 함수 안에서 입력을 넘길 자리에 부릅니다. 이번 틱의 시간이 흐르고 디렉터가 입력을 받으면(`GameModeComponent::isAcceptingInput`) 입력 함수를 부릅니다. */
        void dispatchInput( GameObjectManager& manager, GameModeComponent& gameMode );
        /** @brief 이번 프레임의 스폰 예산입니다(`tryStartSpawn` 과 같은 예산, `SimulationViewSync::flush` 에 넘긴다). */
        FrameTimeBudget& getSpawnBudget() { return _spawnBudget; }
        /**
         * @brief 풀 @p pool 에서 꺼낸 모습 목록 @p inoutListView 를 @p count 개로 맞춥니다. 남으면 뒤에서 돌려주고, 모자라면 스폰 예산 안에서 @p pInstanceName 으로 꺼냅니다. 지워진 모습은 목록에서 빼고 다시 꺼냅니다.
         * @return 예산이 닳아 모자란 채 멈췄으면 false 입니다(다음 갱신에 다시 부른다). 프리팹을 세울 수 없으면 모자라도 true 입니다 — 다시 불러도 같다(오류는 풀이 남긴다).
         */
        [[nodiscard]] bool resizePooledViews( GameObjectManager& manager, PrefabPool& pool, size_t count, const utf8* pInstanceName, vector<GameObjectHandle>& inoutListView );
        /** @brief 이번 틱의 시간이 흘렀으면 true 입니다(멈춘 프레임에도 갱신은 온다). */
        bool isTimeRunning() const { return _bTimeRunning == SW_TRUE; }
        /**
         * @brief 이 뷰의 HUD 뷰모델이 없으면 만들고 이 오브젝트의 HUD 에 건 뒤 돌려줍니다. 뷰모델은 베이스가 소유하고 HUD 는 빌려 쓴다.
         * @details 파생은 멤버를 두지 않고 형식 이름만 적는다. 플레이가 끝나면 베이스(`onEndPlay`)가 지우고(지워지는 뷰모델은 HUD 가 스스로 뗀다) 다음 플레이의 첫 호출이 새로 만든다.
         *          같은 뷰모델이면 거는 일은 아무것도 하지 않는다. HUD 가 없는 씬이면 값만 들고 보일 곳이 없다.
         *          판의 결과 글은 뷰모델을 `MatchHUDViewModel` 에서 물려받으면 베이스가 갱신 함수 뒤에 넣는다(디렉터가 `MatchGameModeComponent` 일 때) — 파생은 결과 칸을 두지도 넣지도 않는다.
         * @tparam TViewModel 이 뷰의 뷰모델 형식(`REFLECT_BODY( Override )` 를 단 `UIViewModel` 파생). 뷰 하나에 하나다(HUD 하나가 뷰모델 하나를 받는다). 든 것과 다른 형식을 청하면 치명 오류로 멈춘다.
         */
        template <class TViewModel>
        TViewModel& ensureHUDViewModel()
        {
            if ( _hudViewModel == nullptr )
                _hudViewModel = make_unique<TViewModel>();
            return static_cast<TViewModel&>( bindHUDViewModel( TViewModel::StaticType() ) );
        }
        /** @brief 이번 플레이에 HUD 뷰모델을 만들었으면 true 입니다. */
        bool hasHUDViewModel() const { return _hudViewModel != nullptr; }
        /**
         * @brief 디렉터의 판 번호(`GameModeComponent::getViewRevision`)가 마지막으로 맞춘 번호와 다르면 true 이고 그 번호를 맞춘 것으로 적습니다.
         * @details 판이 바뀔 때만 다시 짓는 모습(배치 · 지도 · 칸)을 가릅니다. 플레이가 끝나면 맞춘 번호를 지워 다음 플레이의 첫 호출이 true 다 — 뷰마다 맞춘 번호 칸과 지우는 줄을 두지 않는다.
         *          맞추다 실패해 다음 프레임에 다시 봐야 하면 `invalidateViewRevision` 을 부른다.
         */
        [[nodiscard]] bool consumeViewRevision( const GameModeComponent& gameMode );
        /** @brief 맞춘 번호를 지워 다음 `consumeViewRevision` 이 true 가 되게 합니다(맞추지 못한 칸이 남았다 · 모습을 걷었다). */
        void invalidateViewRevision() { _shownViewRevision = 0; }
        /** @brief 이번 플레이에 한 번이라도 맞췄으면 true 입니다. 처음 세우기와 복원 뒤 다시 세우기를 가르는 뷰가 `consumeViewRevision` 앞에서 읽는다. */
        bool isViewRevisionShown() const { return _shownViewRevision != 0; }
        /**
         * @brief 묶음 @p batches(`PrefabViewPool` 몇 개든, `std::tie( _a, _b )` 로 넘긴다)를 비우고 @p draw 로 이번 프레임 모습을 적은 뒤, 적지 않은 나머지 인스턴스를 끕니다.
         * @details @p draw 는 파생 형식 `TView` 의 그리기 멤버이고 @p args 를 그대로 받는다. begin · end 짝을 한 곳에 둬 빠뜨린 end 가 지난 프레임 모습을 남기지 않게 한다.
         *          묶음은 서로 독립이라 begin 은 모두 먼저, end 는 모두 나중에 한다. 묶음 몇 개든 오버로드는 이 하나다(묶음 쌍이 인자 둘로 갈라져 있으면 오버로드 해석이 모호하다).
         */
        template <typename... TBatch, typename TView, typename... TParams, typename... TArgs>
        void drawFrame( const std::tuple<TBatch&...>& batches, GameObjectManager& manager, void ( TView::*draw )( TParams... ), TArgs&&... args )
        {
            std::apply( []( TBatch&... batch )
            { ( batch.begin(), ... ); }, batches );
            ( static_cast<TView&>( *this ).*draw )( std::forward<TArgs>( args )... );
            std::apply( [&manager]( TBatch&... batch )
            { ( batch.end( manager ), ... ); }, batches );
        }
        /** @brief 등록한 묶음 모두(`registerViewBatch`)로 하는 `drawFrame` 입니다. 뷰의 묶음을 프레임마다 모두 다시 적는 뷰는 묶음 목록을 적지 않는다. */
        template <typename TView, typename... TParams, typename... TArgs>
        void drawFrame( GameObjectManager& manager, void ( TView::*draw )( TParams... ), TArgs&&... args )
        {
            beginViewBatches();
            ( static_cast<TView&>( *this ).*draw )( std::forward<TArgs>( args )... );
            endViewBatches( manager );
        }
        /**
         * @brief 씬에 둔 몸 @p body 의 메시를 켜고 크기 @p scale · 가운데 @p center(절대 자리)로 둡니다.
         * @return 둔 메시(회전 같은 덧칸을 호출자가 더한다). 몸이 없거나 메시가 없으면 nullptr 입니다.
         */
        static MeshComponent* placeBody( GameObjectManager& manager, const GameObjectHandle& body, const AbsolutePosition& center, const float3& scale );
        /** @brief 씬에 둔 오브젝트 @p object 의 뿌리 장면 컴포넌트를 크기 @p scale · 가운데 @p center(절대 자리)로 둡니다. 보이기는 건드리지 않는다. 오브젝트나 뿌리가 없으면 아무 일도 하지 않습니다. */
        static void placeRoot( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center, const float3& scale );
        /** @brief 씬에 둔 오브젝트 @p object 를 @p center(절대 자리)로 옮기고 그 VFX 를 처음부터 틉니다. 오브젝트나 VFX 가 없으면 false 입니다. */
        static bool playEffect( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center );
        /** @brief 상태 @p bActive 가 켜지는 순간에만 `playEffect` 합니다. @p bShown 은 지난 프레임의 상태이고 여기서 고친다. 새로 틀었으면 true 입니다. */
        static bool playEffectOnStart( GameObjectManager& manager, const GameObjectHandle& object, const AbsolutePosition& center, bool bActive, uint8& bShown );
        /** @brief 씬에 둔 몸 @p body 의 메시를 숨깁니다. 몸이 없으면 아무 일도 하지 않습니다. */
        static void hideBody( GameObjectManager& manager, const GameObjectHandle& body );
        void        onRegister( GameObjectManager& manager ) override;

    private:
        /** @brief 든 HUD 뷰모델이 형식 @p pType 인지 확인하고 이 오브젝트의 HUD 에 건 뒤 돌려줍니다(`ensureHUDViewModel` 의 형식 없는 몸통). */
        UIViewModel& bindHUDViewModel( const TypeInfo* pType );

        /** @brief 틱 뒤 게임 스레드: 판이 열렸으면 갱신 함수를 부릅니다. */
        void updateOpenGame( GameObjectManager& manager );
        /** @brief 등록한 묶음을 모두 비웁니다(`drawFrame` 의 앞). */
        void beginViewBatches();
        /** @brief 등록한 묶음마다 이번 프레임에 적지 않은 인스턴스를 끕니다(`drawFrame` 의 뒤). */
        void endViewBatches( GameObjectManager& manager );
        /** @brief 로컬 사용자 @p localUser 의 디렉터 입력 트랙 이름입니다(오브젝트 이름 + 뷰 형식 + 사용자. 트랙 종류는 `ControlIntentTrackType::GameModeInput` 이 가르므로 이름에 표지를 붙이지 않는다). 재생은 이 이름으로 답을 찾는다. */
        hashed_string makeInputTrackName( uint32 localUser ) const;

    private:
        /** @brief 판을 여는 프레임에 칸 · 건물 수백 개가 한꺼번에 서면 게임 스레드가 수십 ms 멈춘다(농장 192 개 30 ms). 기본값은 외형 줄의 프레임 예산(`CharacterMeshCacheSettings`)과 같다. */
        PROPERTY( Category = "View", DisplayName = "Spawn Budget", Min = 1, Units = us, Tooltip = "Game thread time per frame for spawning view objects; the rest waits for the next frames" )
        uint32 _spawnBudgetMicroseconds{ 500 };
        PROPERTY( NoSave )
        FrameTimeBudget _spawnBudget; ///< 갱신 함수를 부르기 앞마다 새로 채운다
        PROPERTY( NoSave )
        GameModeViewBinding _binding;
        PROPERTY( NoSave )
        TComponentHandle<GameModeComponent> _gameMode;
        PROPERTY( NoSave )
        vector<Batch> _listViewBatch; ///< 스스로 등록한 모습 묶음(멤버의 주소 — 생성자에서 채워지고 바뀌지 않는다)
        PROPERTY( NoSave )
        unique_ptr<UIViewModel> _hudViewModel; ///< HUD 가 보는 값(`ensureHUDViewModel` 이 만들고 `onEndPlay` 가 지운다. HUD 는 빌려 쓴다)
        PROPERTY( NoSave )
        uint32 _shownViewRevision; ///< 마지막으로 맞춘 디렉터의 판 번호(0 이면 아직 — 열린 디렉터의 판은 1 부터다)
        PROPERTY( NoSave )
        uint8                  _bTimeRunning : 1;
        [[maybe_unused]] uint8 _reserved     : 7;
    };
} // namespace sw
