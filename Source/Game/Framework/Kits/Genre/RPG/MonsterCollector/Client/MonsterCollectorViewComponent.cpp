#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Client/MonsterCollectorHUDViewModel.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeInput;
    class GameObjectManager;
    class MonsterCollectorGameModeComponent;
    class MonsterCollectorHUDViewModel;

    /**
     * @class MonsterCollectorViewComponent
     * @brief 걷는 동안은 `Move` · 쉬기, 전투 중에는 기술 고르기 · 기술 · 볼 · 교체 · 도망을 디렉터 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "MonsterCollector", DisplayName = "Monster Collector Avatar",
             Tooltip = "Client side of a MonsterCollector outing: sends commands to the Monster Collector Game Mode on the same object, draws the glade and the foe and fills the HUD" )
    class MonsterCollectorViewComponent : public GameModeViewComponent
    {
    private:
        // 모습의 크기(m)와 입력 문턱입니다.
        static constexpr float3  kRestSize      = float3( 1.2f, 0.3f, 1.2f );
        static constexpr float3  kLeadOffset    = float3( 1.0f, 0.0f, 0.6f );
        static constexpr float3  kFoeOffset     = float3( 3.0f, 0.0f, 0.0f );
        static constexpr float3  kSlotOffset    = float3( 0.0f, 0.0f, -1.6f ); ///< 2:2 둘째 자리
        static constexpr float3  kPlayerScale   = float3( 1.2f, 1.2f, 1.2f );
        static constexpr float3  kMonsterScale  = float3( 1.4f, 0.8f, 1.4f );
        static constexpr float32 kMoveThreshold = 0.5f; ///< 축이 이보다 기울어야 고른 기술을 옮긴다(스틱 떨림을 고르기로 읽지 않게)

        /** @brief 종의 이름(현지화 키)입니다. 카탈로그에 없으면 비어 있습니다. */
        static string_view findSpeciesName( const MonsterCollectorCatalog& catalog, const MonsterInstance& monster )
        {
            const MonsterSpeciesDef* const pSpecies = catalog.findSpecies( monster._speciesID );
            return pSpecies != nullptr ? string_view{ pSpecies->_name } : string_view{};
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit MonsterCollectorViewComponent( GameObject& owner );
        ~MonsterCollectorViewComponent() override;

        void onBeginPlay() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 HUD · 그리기를 합니다. */
        void updateAvatar( GameObjectManager& manager, MonsterCollectorGameModeComponent& director );
        void submitInput( const GameModeInput& input, MonsterCollectorGameModeComponent& director );
        void submitExploreInput( MonsterCollectorGameModeComponent& director, const GameModeInput& input );
        void submitBattleInput( MonsterCollectorGameModeComponent& director, const GameModeInput& input );
        /** @brief 고른 기술을 나선 개체의 빈 슬롯이 아닌 것으로 맞추고, `Move` 축을 한 번 기울였으면 다음 기술로 옮깁니다. */
        void updateMoveSlot( const MonsterCollectorGameModeComponent& director, float32 axis );
        /** @brief 기다리는 진화의 분기를 `Move` 축으로 고릅니다. */
        void updateBranch( int32 branchCount, float32 axis );
        void updateHUD( const MonsterCollectorGameModeComponent& director );
        /** @brief 고른 상대 자리입니다. 그 자리가 비었으면 남은 상대 자리입니다. */
        int32 findTargetPosition( const MonsterBattle& battle ) const;
        /** @brief 쉼터 · 플레이어 · 상대를 그립니다. */
        void draw( const MonsterCollectorGameModeComponent& director, GameObjectManager& manager );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the player and cycles the battle move (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that uses the chosen move (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Target Action", Tooltip = "InputMap action that aims the next move at the other opposing monster in a double battle (required)" )
        hashed_string _targetAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ball Action", Tooltip = "InputMap action that throws a ball (required)" )
        hashed_string _ballAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Switch Action", Tooltip = "InputMap action that brings in the next usable monster (required)" )
        hashed_string _switchAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Run Action", Tooltip = "InputMap action that runs from the battle (required)" )
        hashed_string _runAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Rest Action", Tooltip = "InputMap action that rests at the camp (required)" )
        hashed_string _restAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Deposit Action", Tooltip = "InputMap action that deposits the last party monster in the box at the camp (required)" )
        hashed_string _depositAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Withdraw Action", Tooltip = "InputMap action that brings the first boxed monster to the party at the camp (required)" )
        hashed_string _withdrawAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Swap Lead Action", Tooltip = "InputMap action that swaps the first two party monsters at the camp (required)" )
        hashed_string _swapLeadAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Challenge Action", Tooltip = "InputMap action that challenges the trainer (required)" )
        hashed_string _challengeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Stone Action", Tooltip = "InputMap action that uses an evolution stone on the lead (required)" )
        hashed_string _stoneAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Replace Move Action", Tooltip = "InputMap action that makes the monster forget the move slot picked in the last battle and learn the move it could not (required)" )
        hashed_string _replaceMoveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Devolve Action", Tooltip = "InputMap action that sends the lead back to its earlier species at the camp (required)" )
        hashed_string _devolveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Give Item Action", Tooltip = "InputMap action that hands the next held item to the lead at the camp (required)" )
        hashed_string _giveItemAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Trade Action", Tooltip = "InputMap action that trades the lead with the trading partner (required)" )
        hashed_string _tradeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Breed Action", Tooltip = "InputMap action that asks the first two party monsters for an egg at the camp (required)" )
        hashed_string _breedAction{};

        PROPERTY( Required, Category = "View", DisplayName = "Body Prefab", Tooltip = "Prefab with one mesh, feet at its origin and one metre tall, spawned for the player" )
        AssetRef<PrefabAsset> _bodyPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Monster Prefab", Tooltip = "Prefab with one mesh, feet at its origin and one metre tall, spawned for every monster the view shows" )
        AssetRef<PrefabAsset> _monsterPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Prefab", Tooltip = "One-metre cube prefab, spawned for every marker the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Lead Color" )
        SRGBColor _leadColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Foe Color" )
        SRGBColor _foeColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Rest Color" )
        SRGBColor _restColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Alternate Color", Tooltip = "Color of a monster with the alternate color (MonsterInstance::isAlternateColor)" )
        SRGBColor _alternateColor{};

        PROPERTY( NoSave )
        PrefabViewPool _bodies;
        PROPERTY( NoSave )
        PrefabViewPool _monsters;
        PROPERTY( NoSave )
        PrefabViewPool _markers;
        PROPERTY( NoSave )
        int32 _moveSlot; ///< 고른 기술 슬롯
        PROPERTY( NoSave )
        int32 _shownBranchCount; ///< 앞 프레임에 고르던 진화 분기 수(0 이면 고르지 않았다)
        PROPERTY( NoSave )
        AxisStepEdge _moveSlotEdge; ///< 놓아야 다음 기술을 고른다
        PROPERTY( NoSave )
        int32 _targetSlot; ///< 2:2 에서 노리는 상대 자리
    };

    MonsterCollectorViewComponent::MonsterCollectorViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&MonsterCollectorViewComponent::updateAvatar, &MonsterCollectorViewComponent::submitInput>() )
        , _bodies{ *this }
        , _monsters{ *this }
        , _markers{ *this }
        , _moveSlot{ 0 }
        , _shownBranchCount{ 0 }
        , _moveSlotEdge{}
        , _targetSlot{ 0 }
    {
    }

    MonsterCollectorViewComponent::~MonsterCollectorViewComponent() = default;

    void MonsterCollectorViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _moveSlot         = 0;
        _shownBranchCount = 0;
        _targetSlot       = 0;
        _moveSlotEdge.reset();
    }

    void MonsterCollectorViewComponent::updateAvatar( GameObjectManager& manager, MonsterCollectorGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateHUD( director );
        drawFrame( manager, &MonsterCollectorViewComponent::draw, director, manager );
    }

    void MonsterCollectorViewComponent::submitInput( const GameModeInput& input, MonsterCollectorGameModeComponent& director )
    {
        if ( director.getPhase() == MonsterCollectorPhase::Explore )
            submitExploreInput( director, input );
        else if ( director.getPhase() == MonsterCollectorPhase::Battle )
            submitBattleInput( director, input );
    }

    void MonsterCollectorViewComponent::submitExploreInput( MonsterCollectorGameModeComponent& director, const GameModeInput& input )
    {
        // 진화를 기다리면 좌우로 분기를 고르고 공격이 확인, 도망이 취소다.
        const int32 branchCount = director.getPendingBranchCount();
        if ( _shownBranchCount == 0 && branchCount > 0 )
            _moveSlot = 0; // 지난 전투에서 고른 기술 칸이 분기 고르기로 이어지지 않게 첫 분기부터 고른다
        _shownBranchCount = branchCount;
        if ( branchCount > 0 )
        {
            updateBranch( branchCount, input.getVector2D( _moveAction )._x );
            if ( input.wasActionTriggered( _attackAction ) )
                (void)director.submitEvolve( _moveSlot );
            else if ( input.wasActionTriggered( _runAction ) )
                (void)director.submitCancelEvolution();
            return;
        }
        if ( input.wasActionTriggered( _devolveAction ) )
            (void)director.submitDevolve();
        // 쉼터 밖은 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        const float2 move = input.getVector2D( _moveAction );
        _moveSlotEdge.hold( move._x, kMoveThreshold );
        (void)director.submitMove( move );
        if ( input.wasActionTriggered( _ballAction ) )
            (void)director.submitThrowBall();
        if ( input.wasActionTriggered( _restAction ) )
            (void)director.submitRest();
        if ( input.wasActionTriggered( _depositAction ) )
            (void)director.submitDeposit();
        if ( input.wasActionTriggered( _withdrawAction ) )
            (void)director.submitWithdraw();
        if ( input.wasActionTriggered( _swapLeadAction ) )
            (void)director.submitSwapLead();
        if ( input.wasActionTriggered( _challengeAction ) )
            (void)director.submitChallenge();
        if ( input.wasActionTriggered( _stoneAction ) )
            (void)director.submitUseStone();
        if ( input.wasActionTriggered( _tradeAction ) )
            (void)director.submitTrade();
        if ( input.wasActionTriggered( _giveItemAction ) )
            (void)director.submitGiveItem();
        if ( input.wasActionTriggered( _breedAction ) )
            (void)director.submitBreed();
        if ( input.wasActionTriggered( _replaceMoveAction ) )
            (void)director.submitReplaceMove( _moveSlot );
        else if ( input.wasActionTriggered( _runAction ) )
            (void)director.submitSkipMove(); // 진화와 같이 도망이 취소다
    }

    void MonsterCollectorViewComponent::updateBranch( int32 branchCount, float32 axis )
    {
        // 분기는 기술 슬롯 고르기와 같은 칸(`_moveSlot`)을 쓴다 — 진화를 기다리는 동안은 전투가 없다.
        _moveSlot = MathUtil::wrapIndex( _moveSlot + _moveSlotEdge.consume( axis, kMoveThreshold ), branchCount );
    }

    void MonsterCollectorViewComponent::updateMoveSlot( const MonsterCollectorGameModeComponent& director, float32 axis )
    {
        const MonsterInstance* const pLead     = director.findLead();
        const int32                  fresh     = _moveSlotEdge.consume( axis, kMoveThreshold );
        const int32                  moveCount = pLead != nullptr ? pLead->countMoves() : 0; // 슬롯은 앞에서부터 찬다
        if ( moveCount <= 0 )
            return;
        _moveSlot = MathUtil::wrapIndex( _moveSlot + fresh, moveCount );
    }

    void MonsterCollectorViewComponent::submitBattleInput( MonsterCollectorGameModeComponent& director, const GameModeInput& input )
    {
        updateMoveSlot( director, input.getVector2D( _moveAction )._x );
        // 쓸 수 없는 명령(빈 볼 · 교체 대기 중의 기술)은 디렉터가 거절하고 판은 그대로다.
        if ( input.wasActionTriggered( _targetAction ) )
            _targetSlot = MathUtil::wrapIndex( _targetSlot + 1, director.getBattle().getSlotCount() );
        if ( input.wasActionTriggered( _attackAction ) )
        {
            (void)director.submitAttack( _moveSlot, _targetSlot < director.getBattle().getSlotCount() ? _targetSlot : 0 );
        }
        else if ( input.wasActionTriggered( _ballAction ) )
        {
            (void)director.submitBall();
        }
        else if ( input.wasActionTriggered( _runAction ) )
        {
            (void)director.submitRun();
        }
        else if ( input.wasActionTriggered( _switchAction ) )
        {
            const int32 active    = director.getBattle().getActiveIndex( director.getCommandPosition() );
            const int32 partySize = static_cast<int32>( director.getBattle().getParty( kPlayerTeam ).size() );
            for ( int32 offset = 1; offset < partySize; ++offset )
            {
                if ( director.submitSwitch( ( active + offset ) % partySize ) )
                    break;
            }
        }
    }

    void MonsterCollectorViewComponent::updateHUD( const MonsterCollectorGameModeComponent& director )
    {
        const MonsterCollectorCatalog* const pCatalog   = director.findCatalog();
        const MonsterInstance* const         pLead      = director.findLead();
        const bool                           bLeadKnown = pCatalog != nullptr && pLead != nullptr;
        if ( bLeadKnown == false )
            return;
        MonsterCollectorHUDViewModel& hud     = ensureHUDViewModel<MonsterCollectorHUDViewModel>();
        const bool                    bBattle = director.getPhase() == MonsterCollectorPhase::Battle;
        hud.setPhase( director.getPhase(), director.getMatchResult(), director.isAwaitingSwitch() );
        hud.set( hud._leadName, findSpeciesName( *pCatalog, *pLead ) );
        hud.set( hud._leadLevel, pLead->_level );
        hud.set( hud._leadHP, pLead->_hp );
        hud.set( hud._leadMaxHP, pLead->getMaxHP() );
        hud.set( hud._remainingBallCount, director.getRemainingBallCount() );
        hud.set( hud._captureCount, director.getCaptureCount() );
        hud.set( hud._captureGoal, director.getCaptureGoal() );
        hud.setShown( hud._restVisibility, director.getPhase() == MonsterCollectorPhase::Explore && director.isNearRest() );
        hud.set( hud._dexSeenCount, director.getStorage().getSeenCount() );
        hud.set( hud._dexCaughtCount, director.getStorage().getCaughtCount() );
        hud.setShown( hud._tradeVisibility, director.isTradeReady() );
        if ( bBattle == false )
            return;
        const MonsterInstance& foe = director.getBattle().getActive( findTargetPosition( director.getBattle() ) );
        hud.set( hud._foeName, findSpeciesName( *pCatalog, foe ) );
        hud.set( hud._foeLevel, foe._level );
        hud.set( hud._foeHP, foe._hp );
        const MonsterMoveDef* const pMove = pCatalog->findMove( pLead->_arrMove[_moveSlot]._moveID );
        hud.set( hud._moveName, pMove != nullptr ? string_view{ pMove->_name } : string_view{} );
    }

    int32 MonsterCollectorViewComponent::findTargetPosition( const MonsterBattle& battle ) const
    {
        const int32 slot     = _targetSlot < battle.getSlotCount() ? _targetSlot : 0;
        const int32 position = MonsterBattle::computePosition( kEnemyTeam, slot );
        return battle.isStanding( position ) ? position : MonsterBattle::computePosition( kEnemyTeam, battle.getSlotCount() - 1 - slot );
    }

    void MonsterCollectorViewComponent::draw( const MonsterCollectorGameModeComponent& director, GameObjectManager& manager )
    {
        _markers.showStanding( manager, _markerPrefab, director.getRestPosition(), kRestSize, _restColor );
        const AbsolutePosition player = director.getPlayerPosition();
        (void)_bodies.show( manager, _bodyPrefab, player, kPlayerScale, 0.0f, _playerColor ); // 실패는 배치가 한 번 알린다
        const MonsterCollectorCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        const auto pickColor = [&]( const MonsterInstance& monster, const SRGBColor& color )
        { return monster.isAlternateColor( *pCatalog ) ? _alternateColor : color; };
        const MonsterInstance* const pFieldMonster = director.findFieldMonster();
        if ( director.getPhase() == MonsterCollectorPhase::Explore && pFieldMonster != nullptr )
            (void)_monsters.show( manager, _monsterPrefab, director.getFieldMonsterPosition(), kMonsterScale, 0.0f, pickColor( *pFieldMonster, _foeColor ) );
        if ( director.getPhase() != MonsterCollectorPhase::Battle )
            return;
        const MonsterBattle& battle = director.getBattle();
        for ( int32 slot = 0; slot < battle.getSlotCount(); ++slot )
        {
            const float3 slotOffset   = kSlotOffset * static_cast<float32>( slot );
            const int32  leadPosition = MonsterBattle::computePosition( kPlayerTeam, slot );
            const int32  foePosition  = MonsterBattle::computePosition( kEnemyTeam, slot );
            if ( battle.isStanding( leadPosition ) )
                (void)_monsters.show( manager, _monsterPrefab, player + ( kLeadOffset + slotOffset ), kMonsterScale, 0.0f, pickColor( battle.getActive( leadPosition ), _leadColor ) );
            if ( battle.isStanding( foePosition ) )
                (void)_monsters.show( manager, _monsterPrefab, player + ( kFoeOffset + slotOffset ), kMonsterScale, 0.0f, pickColor( battle.getActive( foePosition ), _foeColor ) );
        }
    }
} // namespace sw

#include "MonsterCollectorViewComponent.cpp.gen.inl"
