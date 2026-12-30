#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FightingHUDViewModel
     * @brief 격투 HUD 의 뷰모델입니다. `FightingViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 결과 글은 문서가 들고(번역 키) 여기는 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Fighting HUD View Model" )
    class FightingHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Player Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _playerHealthRatio{ 1.0f }; ///< 두 쪽 체력 비율(0..1)입니다
        PROPERTY( DisplayName = "Opponent Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _opponentHealthRatio{ 1.0f };
        PROPERTY( DisplayName = "Player Meter Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _playerMeterRatio{ 0.0f }; ///< 두 쪽 파워 게이지 비율(0..1)입니다. 게이지가 없는 대전이면 0 입니다
        PROPERTY( DisplayName = "Opponent Meter Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _opponentMeterRatio{ 0.0f };
        PROPERTY( DisplayName = "Player Rounds" )
        int32 _playerRounds{ 0 }; ///< 두 쪽 라운드 승입니다
        PROPERTY( DisplayName = "Opponent Rounds" )
        int32 _opponentRounds{ 0 };
        PROPERTY( DisplayName = "Seconds Remaining" )
        int32 _secondsRemaining{ 0 }; ///< 라운드의 남은 시간(초)입니다. 보이는 값은 올린 정수다
        PROPERTY( DisplayName = "Training Visibility" )
        WidgetVisibility _trainingVisibility{ WidgetVisibility::Collapsed }; ///< 훈련 대전이면 훈련 표지를 보입니다
        PROPERTY( DisplayName = "Draft Text" )
        string _draftText{}; ///< 밴픽 안내 줄입니다. 밴픽이 아니면 빈 글입니다
    };

    /**
     * @class FightingViewComponent
     * @brief `Move` 축을 넘패드 방향으로, 버튼 액션 누름을 카탈로그 버튼 비트로 바꿔 디렉터에 넘기고 두 몸 · HUD 를 맞춥니다.
     */
    REFLECT( Category = "Fighting", DisplayName = "Fighting View",
             Tooltip = "Client side of a Fighting match: sends input commands to the Fighting Game Mode on the same object and shows both fighters and the HUD" )
    class FightingViewComponent : public GameModeViewComponent
    {
    private:
        /** @brief 2D 축을 넘패드 방향으로 바꿉니다(가운데 5, 오른쪽 +1, 위 +3). */
        static uint8 toDirection( const float2& move, float32 deadZone )
        {
            constexpr int32 kCenter    = 5;
            constexpr int32 kRowLength = 3;
            return static_cast<uint8>( kCenter + ControlIntent::toStep( move._x, deadZone ) + kRowLength * ControlIntent::toStep( move._y, deadZone ) );
        }
        /** @brief 지금 자세의 몸 높이입니다(대전의 허트 높이와 같은 데이터). */
        static float32 computeBodyHeight( const FighterInstance& fighter, const FightingRules& rules )
        {
            const bool bDown = fighter._state == FighterState::Down || fighter._state == FighterState::Knockout;
            if ( bDown )
                return rules._downBodyHeight;
            if ( fighter._state == FighterState::Juggle )
                return rules._juggleBodyHeight;
            return fighter._posture == FighterPosture::Crouching ? fighter._pDef->_crouchHeight : fighter._pDef->_standHeight;
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit FightingViewComponent( GameObject& owner );
        ~FightingViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 몸 · HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, FightingGameModeComponent& director );
        void submitInput( const GameModeInput& input, FightingGameModeComponent& director );
        /** @brief 밴픽: 좌우로 후보를 옮기고, 버튼을 누르면 그 후보부터 고를 수 있는 첫 캐릭터를 금지하거나 고릅니다. */
        void submitDraftInput( const GameModeInput& input, FightingGameModeComponent& director );
        /** @brief 캐릭터 @p player 의 몸 오브젝트를 대전의 자리 · 자세 높이에 둡니다. */
        void updateBody( GameObjectManager& manager, const FightingGameModeComponent& director, int32 player, GameObjectHandle body ) const;
        /** @brief 캐릭터 @p player 가 쏜 투사체의 몸 @p body 를 그 자리 · 판정 상자 크기로 보이고, 날아가는 것이 없으면 숨깁니다. 몸을 두지 않은 씬은 아무 일도 없습니다. */
        void updateProjectile( GameObjectManager& manager, const FightingGameModeComponent& director, int32 player, const GameObjectHandle& body ) const;
        void updateHUD( const FightingGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action turned into a numpad direction (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Button Actions", Tooltip = "InputMap actions of the attack buttons, in the catalog's button order (required)" )
        vector<hashed_string> _listButtonAction{};
        PROPERTY( Category = "Input", DisplayName = "Training Action", Tooltip = "InputMap action that turns training on and off (empty = the match has no training switch)" )
        hashed_string _trainingAction{};
        PROPERTY( Category = "Input", DisplayName = "Dead Zone", Tooltip = "An axis below this is neutral", Min = 0.0, Max = 1.0 )
        float32 _deadZone{ 0.4f };
        PROPERTY( Category = "Scene", DisplayName = "Player Body", Tooltip = "Object shown as player 0" )
        GameObjectHandle _playerBody{};
        PROPERTY( Category = "Scene", DisplayName = "Opponent Body", Tooltip = "Object shown as player 1" )
        GameObjectHandle _opponentBody{};
        PROPERTY( Category = "Scene", DisplayName = "Player Projectile", Tooltip = "Object (with a mesh) shown as the projectile of player 0 while it flies" )
        GameObjectHandle _playerProjectile{};
        PROPERTY( Category = "Scene", DisplayName = "Opponent Projectile", Tooltip = "Object (with a mesh) shown as the projectile of player 1 while it flies" )
        GameObjectHandle _opponentProjectile{};

        PROPERTY( NoSave )
        int32 _draftChoice{ 0 }; ///< 밴픽에서 가리키는 후보
        PROPERTY( NoSave )
        AxisStepEdge _draftEdge{};
    };

    FightingViewComponent::FightingViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&FightingViewComponent::updateView, &FightingViewComponent::submitInput>() )
    {
    }

    FightingViewComponent::~FightingViewComponent() = default;

    void FightingViewComponent::updateView( GameObjectManager& manager, FightingGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateBody( manager, director, FightingGameModeComponent::kPlayer, _playerBody );
        updateBody( manager, director, FightingGameModeComponent::kOpponent, _opponentBody );
        updateProjectile( manager, director, FightingGameModeComponent::kPlayer, _playerProjectile );
        updateProjectile( manager, director, FightingGameModeComponent::kOpponent, _opponentProjectile );
        updateHUD( director );
    }

    void FightingViewComponent::submitDraftInput( const GameModeInput& input, FightingGameModeComponent& director )
    {
        const vector<hashed_string>& listChoice = director.getSetup().getChoices();
        const int32                  count      = static_cast<int32>( listChoice.size() );
        _draftChoice                            = ( _draftChoice + _draftEdge.consume( input.getVector2D( _moveAction )._x, _deadZone ) + count ) % count;
        bool bPressed                           = false;
        for ( const hashed_string& action : _listButtonAction )
        {
            bPressed = input.wasActionTriggered( action ) || bPressed;
        }
        for ( int32 offset = 0; bPressed && offset < count; ++offset )
        {
            if ( director.submitPlayerDraft( listChoice[static_cast<size_t>( ( _draftChoice + offset ) % count )] ) )
                break;
        }
    }

    void FightingViewComponent::submitInput( const GameModeInput& input, FightingGameModeComponent& director )
    {
        if ( director.getSetup().isActive() )
        {
            submitDraftInput( input, director );
            return;
        }
        uint16 buttons = 0;
        for ( size_t index = 0; index < _listButtonAction.size(); ++index )
        {
            if ( input.wasActionTriggered( _listButtonAction[index] ) )
                buttons = static_cast<uint16>( buttons | ( 1u << index ) );
        }
        // 대전이 끝났으면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        (void)director.submitPlayerInput( toDirection( input.getVector2D( _moveAction ), _deadZone ), buttons );
        // 훈련 액션은 버튼 뒤에 읽는다(발동 칸은 읽은 차례로 정해진다 — 액션을 두지 않은 씬의 칸 번호가 그대로다). 넷 대전이면 디렉터가 거절한다.
        const bool bTrainingSwitched = input.wasActionTriggered( _trainingAction );
        if ( bTrainingSwitched )
            (void)director.setTraining( director.getTraining() == 0 );
    }

    void FightingViewComponent::updateBody( GameObjectManager& manager, const FightingGameModeComponent& director, int32 player, GameObjectHandle body ) const
    {
        const FighterInstance& fighter = director.requireMatch().getFighter( player );
        if ( fighter._pDef == nullptr )
            return;
        const float32 height = computeBodyHeight( fighter, director.requireMatch().getSettings() );
        const float32 width  = fighter._pDef->_hurtRadius * 2.0f;
        placeRoot( manager, body, director.getFighterPosition( player ) + float3( 0.0f, height * 0.5f, 0.0f ), float3( width, height, width ) );
    }

    void FightingViewComponent::updateProjectile( GameObjectManager& manager, const FightingGameModeComponent& director, int32 player, const GameObjectHandle& body ) const
    {
        const FighterInstance&   fighter    = director.requireMatch().getFighter( player );
        const FighterProjectile& projectile = fighter._projectile;
        if ( projectile.isActive() == false )
        {
            hideBody( manager, body );
            return;
        }
        // 날아가는 투사체의 기술과 그 판정 상자는 대전이 지킨다(`FightingMatch::validateState` · 카탈로그 읽기).
        const MoveHitbox& hitbox = fighter._pDef->_listMove[static_cast<size_t>( projectile._moveIndex )]._listHitbox.front();
        (void)placeBody( manager, body, AbsolutePosition{ float3( projectile._x, projectile._y, projectile._z ) }, float3( hitbox._width, hitbox._height, hitbox._width ) );
    }

    void FightingViewComponent::updateHUD( const FightingGameModeComponent& director )
    {
        FightingHUDViewModel& hud = ensureHUDViewModel<FightingHUDViewModel>();
        hud.setShown( hud._trainingVisibility, director.getTraining() != 0 );
        hud.setRatio( hud._playerHealthRatio, director.computeHealthRatio( FightingGameModeComponent::kPlayer ) );
        hud.setRatio( hud._opponentHealthRatio, director.computeHealthRatio( FightingGameModeComponent::kOpponent ) );
        hud.set( hud._playerRounds, director.getPlayerRounds() );
        hud.set( hud._opponentRounds, director.getOpponentRounds() );
        hud.setCeil( hud._secondsRemaining, director.computeSecondsRemaining() );
        string                  text; // 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다. 밴 목록은 데이터의 id 그대로다
        const DraftState* const pDraft   = director.getSetup().findDraft();
        const optional<int32>   turnTeam = director.getSetup().findTurnTeam();
        hud.setRatio( hud._playerMeterRatio, director.computeMeterRatio( FightingGameModeComponent::kPlayer ) );
        hud.setRatio( hud._opponentMeterRatio, director.computeMeterRatio( FightingGameModeComponent::kOpponent ) );
        if ( turnTeam.has_value() )
        {
            const DraftState::Turn&      turn       = *pDraft->findTurn();
            const vector<hashed_string>& listChoice = director.getSetup().getChoices();
            const utf8* const            pSide      = *turnTeam == director.getLocalPlayer() ? SW_LOCKEYREF( "Fighting", "SideYour" ) : SW_LOCKEYREF( "Fighting", "SideOpponent" );
            const utf8*                  pAction    = turn._bBan ? SW_LOCKEYREF( "Fighting", "ActionBan" ) : SW_LOCKEYREF( "Fighting", "ActionPick" );
            if ( director.getSetup().isStagePhase() )
                pAction = turn._bBan ? SW_LOCKEYREF( "Fighting", "ActionStageBan" ) : SW_LOCKEYREF( "Fighting", "ActionStagePick" );
            else if ( director.getSetup().isStylePhase() )
                pAction = SW_LOCKEYREF( "Fighting", "ActionStylePick" );
            StringBuilder<constant::buffer::kMax512> bans;
            for ( const hashed_string& ban : pDraft->getBans() )
            {
                bans.appendFormat( " %#", ban.c_str() );
            }
            text = SW_LOCALIZED_MESSAGE( "Fighting", "Draft" )
                       .addKey( "side", pSide )
                       .addKey( "action", pAction )
                       .addInteger( "seconds", static_cast<int32>( pDraft->getRemainingSeconds() ) )
                       .addKey( "choice", director.findChoiceName( listChoice[static_cast<size_t>( _draftChoice % static_cast<int32>( listChoice.size() ) )] ) )
                       .addText( "bans", bans.view() )
                       .str();
        }
        hud.set( hud._draftText, text );
    }
} // namespace sw

#include "FightingViewComponent.cpp.gen.inl"
