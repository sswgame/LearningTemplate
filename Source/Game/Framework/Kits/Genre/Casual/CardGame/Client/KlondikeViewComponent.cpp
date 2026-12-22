#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Client/KlondikeHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/KlondikeGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class KlondikeViewComponent
     * @brief 카드 게임 키트의 클라이언트 쪽 솔리테어 뷰입니다. `Move` 축을 좌우로 한 번 기울일 때 출발 자리(웨이스트 · 열 일곱)가 한 칸 옮겨 가고,
     *        확정 액션은 옮기기, 뽑기 액션은 스톡 뒤집기, 되돌리기 액션은 되돌리기로 디렉터(`KlondikeGameModeComponent`)에 넘깁니다.
     * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_CardGame`, 전용 서버는 짓지 않는다). 디렉터의 명령과 읽기 API 만 쓰고 규칙을 직접 고치지 않는다.
     *          판은 글로 보인다(`KlondikeHUDViewModel`) — 카드 모습(프리팹)은 없다. 고른 자리는 화면 하나의 상태라 판 상태에 싣지 않는다.
     *          다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Klondike View", Tooltip = "Client side of a Klondike deal: picks the source from input, sends draw, move and undo commands and fills the HUD" )
    class KlondikeViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kPickThreshold = 0.5f; ///< 축이 이보다 기울어야 한 칸 옮긴다(스틱 떨림을 고르기로 읽지 않게)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        KlondikeViewComponent();
        ~KlondikeViewComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 HUD 에서 뷰모델을 뗍니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, KlondikeGameModeComponent& director );
        /** @brief 고르기를 옮기고 옮기기 · 뽑기 · 되돌리기를 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, KlondikeGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: left/right steps the picked source (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action", Tooltip = "InputMap action that moves the picked source's top card or run" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Draw Action", Tooltip = "InputMap action that turns over the stock" )
        hashed_string _drawAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Undo Action", Tooltip = "InputMap action that takes back the last move" )
        hashed_string _undoAction{};

        PROPERTY( Transient )
        unique_ptr<KlondikeHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
        PROPERTY( Transient, ReadOnly, Watch = "Klondike.Selected", Tooltip = "Picked source (0 = waste, 1.. = columns left to right)" )
        int32 _selectedSource{ KlondikeGameModeComponent::kWasteSource };
        PROPERTY( Transient )
        AxisStepEdge _pickEdge; ///< 놓아야 다음 칸으로 옮긴다
        PROPERTY( Transient )
        uint32 _shownRevision{ 0 }; ///< 뷰모델에 마지막으로 넣은 판 번호(`KlondikeGame::getRevision`) — 판 · 고른 자리 · 결과가 같으면 글을 다시 짜지 않는다
        PROPERTY( Transient )
        int32 _shownSource{ 0 };
        PROPERTY( Transient )
        MatchResult _shownResult{ MatchResult::Ongoing };
        PROPERTY( Transient )
        uint8 _bBoardShown : 1; ///< 뷰모델에 판을 한 번이라도 넣었는가(뷰모델이 새로 생기면 꺼진다)
    };

    KlondikeViewComponent::KlondikeViewComponent()
        : GameModeViewComponent( GameModeViewBinding::of<&KlondikeViewComponent::updateView, &KlondikeViewComponent::submitInput>() )
        , _hudViewModel{ nullptr }
        , _pickEdge{}
        , _bBoardShown{ SW_FALSE }
    {
    }

    KlondikeViewComponent::~KlondikeViewComponent() = default;

    void KlondikeViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _selectedSource = KlondikeGameModeComponent::kWasteSource;
        _pickEdge.reset();
    }

    void KlondikeViewComponent::destroyViews( GameObjectManager& /*manager*/ )
    {
        _hudViewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
        _bBoardShown = SW_FALSE;
    }

    void KlondikeViewComponent::updateView( GameObjectManager& manager, KlondikeGameModeComponent& director )
    {
        dispatchInput( manager, director );
        GameObject* const pOwner = getOwner();
        if ( pOwner == nullptr )
            return;
        (void)ensureHUDViewModel( _hudViewModel );
        const KlondikeGame& game   = director.getGame();
        const MatchResult   result = director.getMatchResult();
        const bool          bSame  = _bBoardShown == SW_TRUE && _shownRevision == game.getRevision() && _shownSource == _selectedSource && _shownResult == result;
        if ( bSame )
            return; // 글 아홉 줄(카드 글 수십 개)을 만들어 보내도 뷰모델 세터가 같은 값이면 버렸다
        _hudViewModel->setBoard( game, _selectedSource, result );
        _shownRevision = game.getRevision();
        _shownSource   = _selectedSource;
        _shownResult   = result;
        _bBoardShown   = SW_TRUE;
    }

    void KlondikeViewComponent::submitInput( const GameModeInput& input, KlondikeGameModeComponent& director )
    {
        const int32 fresh = _pickEdge.consume( input.getVector2D( _moveAction )._x, kPickThreshold );
        _selectedSource   = MathUtil::clamp( _selectedSource + fresh, KlondikeGameModeComponent::kWasteSource, KlondikeGameModeComponent::kSourceCount - 1 );
        // 갈 데가 없는 옮기기 · 뒤집을 것이 없는 뽑기는 디렉터가 거절한다 — 고른 자리는 결과로 바뀌지 않는다.
        if ( input.wasActionTriggered( _confirmAction ) )
            (void)director.moveFrom( _selectedSource );
        if ( input.wasActionTriggered( _drawAction ) )
            (void)director.drawStock();
        if ( input.wasActionTriggered( _undoAction ) )
            (void)director.undo();
    }
} // namespace sw

#include "KlondikeViewComponent.cpp.gen.inl"
