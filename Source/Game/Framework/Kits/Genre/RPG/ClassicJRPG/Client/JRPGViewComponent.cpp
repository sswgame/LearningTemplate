#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Visual/2D/SpriteComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/DirectionalSpriteComponent.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/JRPGBattleHUDViewModel.h"
#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Component/JRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeInput;
    class GameObjectManager;
    class JRPGGameModeComponent;
    class JRPGBattleHUDViewModel;

    /**
     * @class JRPGViewComponent
     * @brief 걷는 동안은 `Move` · 쉬기, 전투 중에는 적 고르기 · 공격 · 주문 · 방어 · 도망을 디렉터 명령으로 넘기고 판을 그립니다.
     */
    REFLECT( Category = "ClassicJRPG", DisplayName = "JRPG Avatar",
             Tooltip = "Client side of a ClassicJRPG trail: sends commands to the JRPG Game Mode on the same object, draws the trail and the enemies and fills the HUD" )
    class JRPGViewComponent : public GameModeViewComponent
    {
    private:
        // 모습의 크기(m)와 입력 문턱입니다.
        static constexpr float3  kGoalSize        = float3( 1.0f, 1.6f, 1.0f );
        static constexpr float3  kRestSize        = float3( 1.2f, 0.3f, 1.2f );
        static constexpr float32 kRowSpacing      = 1.0f; ///< 한 줄에 선 몸 사이
        static constexpr float32 kBattleDistance  = 3.0f; ///< 전투 중 파티와 적 줄 사이
        static constexpr float32 kTargetThreshold = 0.5f; ///< 축이 이보다 기울어야 고른 적을 옮긴다(스틱 떨림을 고르기로 읽지 않게)
        static constexpr float3  kGateSize        = float3( 0.8f, 2.0f, 0.8f );
        static constexpr float3  kPlaceSize       = float3( 1.0f, 0.6f, 1.0f ); ///< 세계 지도 판 위의 장소 표식
        // 방향 스프라이트 몸이 보는 쪽(요, +Z 가 0 · +X 가 +π/2)입니다. 전투 줄은 파티가 +X 의 적을 마주 본다.
        static constexpr float32 kPartyBattleYaw = MathUtil::kHalfPi;
        static constexpr float32 kEnemyBattleYaw = -MathUtil::kHalfPi;
        static constexpr float32 kStandingYaw    = MathUtil::kPi; ///< 길가에 선 사람은 -Z 를 본다
        static constexpr float32 kJumpDistance   = 1.0f;          ///< 한 프레임에 이보다 멀리 옮겨졌으면 걸은 것이 아니다(지도 이동 · 불러오기 · 판 열기)

        /** @brief 줄 가운데가 0 이 되는 @p index 번째의 어긋남입니다. */
        static float32 computeRowOffset( size_t index, size_t count )
        {
            return ( static_cast<float32>( index ) - static_cast<float32>( count - 1 ) * 0.5f ) * kRowSpacing;
        }

        /** @brief 고르기 커서가 @p visited 번째로 볼 번호입니다 — 축을 기울였으면(@p freshStep) 그 방향으로 한 칸 옮긴 데서, 아니면 @p current 에서 시작해 @p count 를 돈다. */
        static int32 computeCandidate( int32 current, int32 freshStep, int32 visited, int32 count )
        {
            const int32 direction = freshStep != 0 ? freshStep : 1;
            return MathUtil::wrapIndex( current + freshStep + visited * direction, count );
        }

        /** @brief HP 가 가장 낮은 산 멤버입니다. */
        static int32 findWeakestMember( const JRPGParty& party )
        {
            int32 weakest = 0;
            for ( int32 memberIndex = 1; memberIndex < party.getMemberCount(); ++memberIndex )
            {
                const JRPGMember& member   = party.getMember( memberIndex );
                const JRPGMember& current  = party.getMember( weakest );
                const bool        bLowerHP = current.isAlive() == false || member._hp < current._hp;
                if ( member.isAlive() && bLowerHP )
                    weakest = memberIndex;
            }
            return weakest;
        }

        /** @brief 쓰러진 첫 멤버입니다. 없으면 비어 있습니다. */
        static optional<int32> findFallenMember( const JRPGParty& party )
        {
            for ( int32 memberIndex = 0; memberIndex < party.getMemberCount(); ++memberIndex )
            {
                if ( party.getMember( memberIndex ).isAlive() == false )
                    return memberIndex;
            }
            return nullopt;
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit JRPGViewComponent( GameObject& owner );
        ~JRPGViewComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 HUD · 그리기를 합니다. */
        void updateAvatar( GameObjectManager& manager, JRPGGameModeComponent& director );
        void submitInput( const GameModeInput& input, JRPGGameModeComponent& director );
        void submitExploreInput( JRPGGameModeComponent& director, const GameModeInput& input );
        void submitBattleInput( JRPGGameModeComponent& director, const GameModeInput& input );
        /** @brief 세계 지도: `Move` 축으로 갈 장소를 고르고 공격 키로 가며, 지도 키로 닫습니다. */
        void submitWorldMapInput( JRPGGameModeComponent& director, const GameModeInput& input );
        /** @brief 고른 적을 살아 있는 적으로 맞추고, `Move` 축을 한 번 기울였으면 다음 산 적으로 옮깁니다. */
        void updateTarget( const JRPGGameModeComponent& director, float32 axis );
        /** @brief 고른 장소를 지금 있지 않은 장소로 맞추고, `Move` 축을 한 번 기울였으면 다음 장소로 옮깁니다. */
        void updateDestination( const JRPGGameModeComponent& director, float32 axis );
        /** @brief 명령 멤버가 지금 쓸 수 있는 첫 주문을 명령으로 냅니다(피해는 고른 적, 회복은 HP 가 가장 낮은 멤버, 부활은 쓰러진 멤버). 쓸 주문이 없으면 아무 일도 없습니다. */
        void castFirstSpell( JRPGGameModeComponent& director, int32 memberIndex );
        void updateHUD( const JRPGGameModeComponent& director );
        /** @brief 길 · 파티 · 적을 그립니다. 세계 지도가 열린 동안은 지도 판의 장소 표식만 그립니다. */
        void draw( const JRPGGameModeComponent& director, GameObjectManager& manager );
        /** @brief 파티가 지난 프레임에서 걸어온 쪽으로 보는 쪽(`_partyYaw`)을 맞춥니다(방향 스프라이트 몸이 쓴다). @return 이번 프레임에 걸었으면 true 입니다. */
        bool updatePartyFacing( const JRPGGameModeComponent& director );
        /** @brief 도트 스프라이트 몸 하나를 @p foot 에 @p tint 로 세웁니다. 프리팹이 방향 스프라이트면 @p facingYaw · @p bMoving 으로 클립을 고릅니다. */
        void showSprite( GameObjectManager& manager, const AbsolutePosition& foot, const SRGBColor& tint, float32 facingYaw, bool bMoving );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks the party and cycles the battle target (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that attacks the target (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Spell Action", Tooltip = "InputMap action that casts the first usable spell (required)" )
        hashed_string _spellAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Combo Action", Tooltip = "InputMap action that uses the game mode's combo on the target (required)" )
        hashed_string _comboAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Defend Action", Tooltip = "InputMap action that defends this round (required)" )
        hashed_string _defendAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dodge Action", Tooltip = "InputMap action that dodges an enemy combo hit (required)" )
        hashed_string _dodgeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action that jumps over an enemy sweep (required)" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Flee Action", Tooltip = "InputMap action that flees the battle (required)" )
        hashed_string _fleeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Rest Action", Tooltip = "InputMap action that rests at the inn (required)" )
        hashed_string _restAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Equip Action", Tooltip = "InputMap action that wears the next gear from the bag (required)" )
        hashed_string _equipAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Class Change Action", Tooltip = "InputMap action that changes the class of a member at the inn (required)" )
        hashed_string _classChangeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Boost Action", Tooltip = "InputMap action that raises the boost of the next attack or damage spell (required)" )
        hashed_string _boostAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Shot Action", Tooltip = "InputMap action that shoots the weak spot of the target (required)" )
        hashed_string _shotAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ultimate Action", Tooltip = "InputMap action that fires the ultimate of the command member (required)" )
        hashed_string _ultimateAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hero Action", Tooltip = "InputMap action that switches to the next story hero (required)" )
        hashed_string _heroAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dungeon Action", Tooltip = "InputMap action that enters the instance dungeon at its gate (required)" )
        hashed_string _dungeonAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skill Action", Tooltip = "InputMap action that casts the resource technique of the command member (required)" )
        hashed_string _skillAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sub Job Action", Tooltip = "InputMap action that gives the class change member the next sub job at the inn (required)" )
        hashed_string _subJobAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Equip Passive Action", Tooltip = "InputMap action that equips every learned passive (required)" )
        hashed_string _equipPassiveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Field Command Action", Tooltip = "InputMap action that uses the story hero's field command on a nearby NPC (required)" )
        hashed_string _fieldAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Party Chat Action", Tooltip = "InputMap action that plays a party chat at the inn (required)" )
        hashed_string _chatAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "World Map Action", Tooltip = "InputMap action that opens the world map at a gate and closes it (required)" )
        hashed_string _worldMapAction{};
        PROPERTY( Category = "Input", DisplayName = "Class Change Member", Tooltip = "Party member whose class the action changes", Min = 0 )
        int32 _classChangeMember{ 0 };

        PROPERTY( Required, Category = "View", DisplayName = "Body Prefab", Tooltip = "Prefab with a sprite on its root, feet at its origin, spawned for every body the view shows" )
        AssetRef<PrefabAsset> _bodyPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Prefab", Tooltip = "One-metre cube prefab, spawned for every marker the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Party Color" )
        SRGBColor _partyColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Fallen Color" )
        SRGBColor _fallenColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Enemy Color" )
        SRGBColor _enemyColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Target Color" )
        SRGBColor _targetColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Goal Color" )
        SRGBColor _goalColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Rest Color" )
        SRGBColor _restColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "NPC Color" )
        SRGBColor _npcColor{};

        PROPERTY( Transient )
        PrefabViewPool _bodies;
        PROPERTY( Transient )
        PrefabViewPool _markers;
        PROPERTY( Transient )
        int32 _target; ///< 고른 적
        PROPERTY( Transient )
        int32 _boost; ///< 다음 공격 · 피해 주문에 걸 부스트 점수
        PROPERTY( Transient )
        AxisStepEdge _targetEdge; ///< 놓아야 다음 적 · 다음 장소를 고른다
        PROPERTY( Transient )
        int32 _destination; ///< 세계 지도에서 고른 장소
        PROPERTY( Transient )
        float3 _lastPlayer; ///< 지난 프레임에 그린 파티 자리(절대) — 걸어온 쪽을 잰다
        PROPERTY( Transient )
        float32 _partyYaw; ///< 파티가 마지막으로 걸은 쪽
    };

    JRPGViewComponent::JRPGViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&JRPGViewComponent::updateAvatar, &JRPGViewComponent::submitInput>() )
        , _bodies{}
        , _markers{}
        , _target{ 0 }
        , _boost{ 0 }
        , _targetEdge{}
        , _destination{ 0 }
        , _lastPlayer{ 0.0f, 0.0f, 0.0f }
        , _partyYaw{ kPartyBattleYaw }
    {
    }

    JRPGViewComponent::~JRPGViewComponent() = default;

    void JRPGViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _target = 0;
        _boost  = 0;
        _targetEdge.reset();
        _destination = 0;
        _partyYaw    = kPartyBattleYaw; // 걷기 전에는 길이 난 쪽(+X)을 본다
    }

    void JRPGViewComponent::destroyViews( GameObjectManager& manager )
    {
        _bodies.destroyAll( manager );
        _markers.destroyAll( manager );
    }

    void JRPGViewComponent::updateAvatar( GameObjectManager& manager, JRPGGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateHUD( director );
        drawFrame( std::tie( _bodies, _markers ), manager, &JRPGViewComponent::draw, director, manager );
    }

    void JRPGViewComponent::submitInput( const GameModeInput& input, JRPGGameModeComponent& director )
    {
        if ( director.getPhase() == JRPGGamePhase::Explore )
        {
            submitExploreInput( director, input );
        }
        else if ( director.getPhase() == JRPGGamePhase::Battle )
        {
            submitBattleInput( director, input );
        }
        else if ( director.getPhase() == JRPGGamePhase::WorldMap )
        {
            submitWorldMapInput( director, input );
        }
        else if ( director.getPhase() == JRPGGamePhase::Timing )
        {
            // 타이밍 단계인 것은 위에서 보았다. 공격 키는 타격 · 패리, 나머지 둘은 연속 공격을 받는다.
            if ( input.wasActionTriggered( _attackAction ) )
                (void)director.submitTiming( JRPGDefenseResponse::Parry );
            else if ( input.wasActionTriggered( _dodgeAction ) )
                (void)director.submitTiming( JRPGDefenseResponse::Dodge );
            else if ( input.wasActionTriggered( _jumpAction ) )
                (void)director.submitTiming( JRPGDefenseResponse::Jump );
        }
    }

    void JRPGViewComponent::submitExploreInput( JRPGGameModeComponent& director, const GameModeInput& input )
    {
        // 쉼터 밖 · 모자란 돈 · 낄 것 없음 · 전직 조건은 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        const float2 move = input.getVector2D( _moveAction );
        _targetEdge.hold( move._x, kTargetThreshold );
        (void)director.submitMove( move );
        if ( input.wasActionTriggered( _restAction ) )
            (void)director.submitRest();
        if ( input.wasActionTriggered( _equipAction ) )
            (void)director.submitEquip();
        if ( input.wasActionTriggered( _classChangeAction ) )
            (void)director.submitClassChange( _classChangeMember );
        if ( input.wasActionTriggered( _heroAction ) )
            (void)director.submitNextHero();
        if ( input.wasActionTriggered( _dungeonAction ) )
            (void)director.submitDungeon();
        if ( input.wasActionTriggered( _subJobAction ) )
            (void)director.submitSubJob( _classChangeMember );
        if ( input.wasActionTriggered( _equipPassiveAction ) )
            (void)director.submitEquipPassive();
        if ( input.wasActionTriggered( _fieldAction ) )
            (void)director.submitFieldCommand();
        if ( input.wasActionTriggered( _chatAction ) )
            (void)director.submitPartyChat();
        // 문 밖 · 장소가 없는 판은 디렉터가 거절한다. 열렸으면 그 프레임의 HUD · 표식부터 갈 수 있는 장소가 골라져 있게 한다(축은 위에서 읽은 것으로 두어 옮기지 않는다)
        if ( input.wasActionTriggered( _worldMapAction ) && director.submitWorldMap() )
            updateDestination( director, move._x );
    }

    void JRPGViewComponent::submitWorldMapInput( JRPGGameModeComponent& director, const GameModeInput& input )
    {
        updateDestination( director, input.getVector2D( _moveAction )._x );
        const vector<JRPGPlaceDef>& listPlace = director.getPlaceList();
        if ( input.wasActionTriggered( _attackAction ) )
        {
            if ( static_cast<size_t>( _destination ) < listPlace.size() )
                (void)director.submitTravel( listPlace[static_cast<size_t>( _destination )]._id ); // 지금 있는 장소는 디렉터가 거절한다
        }
        else if ( input.wasActionTriggered( _worldMapAction ) )
        {
            (void)director.submitWorldMap();
        }
    }

    void JRPGViewComponent::updateTarget( const JRPGGameModeComponent& director, float32 axis )
    {
        const int32                   freshStep = _targetEdge.consume( axis, kTargetThreshold );
        const vector<JRPGEnemyState>& listEnemy = director.getBattle().getEnemies();
        const int32                   count     = static_cast<int32>( listEnemy.size() );
        for ( int32 visited = 0; visited < count; ++visited )
        {
            const int32 candidate = computeCandidate( _target, freshStep, visited, count );
            if ( listEnemy[static_cast<size_t>( candidate )].isAlive() == false )
                continue;
            _target = candidate;
            return;
        }
    }

    void JRPGViewComponent::updateDestination( const JRPGGameModeComponent& director, float32 axis )
    {
        const int32 freshStep = _targetEdge.consume( axis, kTargetThreshold );
        const int32 count     = static_cast<int32>( director.getPlaceList().size() );
        for ( int32 visited = 0; visited < count; ++visited )
        {
            const int32 candidate = computeCandidate( _destination, freshStep, visited, count );
            if ( candidate == director.getPlaceIndex() )
                continue;
            _destination = candidate;
            return;
        }
    }

    void JRPGViewComponent::castFirstSpell( JRPGGameModeComponent& director, int32 memberIndex )
    {
        const JRPGCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        const JRPGParty&  party   = director.getParty();
        const JRPGMember& caster  = party.getMember( memberIndex );
        const auto        tryCast = [&]( const hashed_string& spellID )
        {
            const JRPGSpellDef* const pSpell = pCatalog->findSpell( spellID );
            if ( pSpell == nullptr )
                return false;
            optional<int32> target = _target;
            if ( pSpell->_kind == JRPGSpellKind::Heal )
                target = findWeakestMember( party );
            else if ( pSpell->_kind == JRPGSpellKind::Revive )
                target = findFallenMember( party );
            if ( target.has_value() == false )
                return false;
            JRPGCommand command = JRPGCommand::makeSpell( spellID, *target );
            command._boost      = pSpell->_kind == JRPGSpellKind::Damage ? _boost : 0;
            if ( director.submitCommand( command ) == false )
                return false;
            _boost = 0;
            return true;
        };
        // 배운 주문 다음에 비급이 연 초식이 온다(`JRPGParty::canUseSpell` 과 같은 규칙). 쓰면 바로 끝나므로 훑는 목록은 바뀌지 않는다.
        for ( const hashed_string& spellID : caster._listSpell )
        {
            if ( tryCast( spellID ) )
                return;
        }
        for ( const JRPGSkillBookProgress& progress : caster._listManual )
        {
            const JRPGSkillBookDef* const pManual = pCatalog->findSkillBook( progress._manualID );
            if ( pManual == nullptr )
                continue;
            for ( const JRPGSkillBookLevel& stage : pManual->_listStage )
            {
                if ( party.isTechniqueUnlocked( memberIndex, stage._techniqueID ) && tryCast( stage._techniqueID ) )
                    return;
            }
        }
    }

    void JRPGViewComponent::submitBattleInput( JRPGGameModeComponent& director, const GameModeInput& input )
    {
        updateTarget( director, input.getVector2D( _moveAction )._x );
        const optional<int32> member = director.findCommandMember();
        if ( member.has_value() == false )
            return;
        // 쓸 수 없는 명령(MP 부족 · 보스전 도망)은 디렉터가 거절하고 판은 그대로다.
        if ( input.wasActionTriggered( _boostAction ) )
        {
            // 누를 때마다 하나씩 올리고, 가진 점수를 넘으면 0 으로 돌아간다.
            _boost = MathUtil::wrapIndex( _boost + 1, director.getBattle().getBoostPoint( *member ) + 1 );
        }
        else if ( input.wasActionTriggered( _attackAction ) )
        {
            JRPGCommand command = JRPGCommand::makeAttack( _target );
            command._boost      = _boost;
            if ( director.submitCommand( command ) )
                _boost = 0;
        }
        else if ( input.wasActionTriggered( _shotAction ) )
        {
            if ( director.submitShot( _target ) )
                _boost = 0;
        }
        else if ( input.wasActionTriggered( _ultimateAction ) )
        {
            (void)director.submitUltimate( *member, _target );
        }
        else if ( input.wasActionTriggered( _spellAction ) )
        {
            castFirstSpell( director, *member );
        }
        else if ( input.wasActionTriggered( _skillAction ) )
        {
            (void)director.submitSkill( _target );
        }
        else if ( input.wasActionTriggered( _comboAction ) )
        {
            (void)director.submitCombo( _target );
        }
        else if ( input.wasActionTriggered( _defendAction ) )
        {
            (void)director.submitCommand( JRPGCommand::makeDefend() );
        }
        else if ( input.wasActionTriggered( _fleeAction ) )
        {
            (void)director.submitFlee();
        }
    }

    void JRPGViewComponent::updateHUD( const JRPGGameModeComponent& director )
    {
        const JRPGCatalog* const pCatalog = director.findCatalog();
        if ( pCatalog == nullptr )
            return;
        JRPGBattleHUDViewModel& hud   = ensureHUDViewModel<JRPGBattleHUDViewModel>();
        const JRPGParty&        party = director.getParty();
        hud.setPhase( director.getPhase(), director.getMatchResult() );
        hud.set( hud._gold, director.getGold() );
        hud.setTiming( director.computeTimingRatio(), director.getTimingStep() >= party.getMemberCount() );
        hud.set( hud._leaderAttack, director.getLeaderAttack() );
        hud.setShown( hud._restVisibility, director.getPhase() == JRPGGamePhase::Explore && director.isNearRest() );
        hud.set( hud._message, director.getMessage() );
        const JRPGPlaceDef* const   pPlace       = director.findPlace();
        const vector<JRPGPlaceDef>& listPlace    = director.getPlaceList();
        const JRPGPlaceDef* const   pDestination = static_cast<size_t>( _destination ) < listPlace.size() ? &listPlace[static_cast<size_t>( _destination )] : nullptr;
        hud.set( hud._placeName, pPlace != nullptr ? string_view{ pPlace->_name } : string_view{} );
        hud.set( hud._destinationName, pDestination != nullptr ? string_view{ pDestination->_name } : string_view{} );
        hud.setShown( hud._gateVisibility, director.getPhase() == JRPGGamePhase::Explore && director.isNearGate() );
        const JRPGMember&   member = party.getMember( director.findCommandMember().value_or( 0 ) ); // 열린 판의 파티는 비지 않는다 — 걷는 동안은 맨 앞 멤버를 보인다
        const JRPGClassDef* pClass = pCatalog->findClass( member._classID );
        hud.set( hud._memberName, pClass != nullptr ? string_view{ pClass->_name } : string_view{} );
        hud.set( hud._memberHP, member._hp );
        hud.set( hud._memberMaxHP, member.getStat( JRPGStat::MaxHP ) );
        hud.set( hud._memberMP, member._mp );
        const vector<JRPGEnemyState>& listEnemy = director.getBattle().getEnemies();
        if ( static_cast<size_t>( _target ) < listEnemy.size() )
        {
            const JRPGEnemyState& enemy  = listEnemy[static_cast<size_t>( _target )];
            const JRPGEnemyDef*   pEnemy = pCatalog->findEnemy( enemy._enemyID );
            hud.set( hud._targetName, pEnemy != nullptr ? string_view{ pEnemy->_name } : string_view{} );
            hud.set( hud._targetHP, enemy._hp );
        }
    }

    void JRPGViewComponent::draw( const JRPGGameModeComponent& director, GameObjectManager& manager )
    {
        const bool bPartyMoving = updatePartyFacing( director );
        if ( director.getPhase() == JRPGGamePhase::WorldMap )
        {
            // 지도 판: 지금 있는 장소는 파티 색, 고른 장소는 고른 적의 색, 나머지는 목표 색이다
            const vector<JRPGPlaceDef>& listPlace = director.getPlaceList();
            for ( size_t placeIndex = 0; placeIndex < listPlace.size(); ++placeIndex )
            {
                const bool       bCurrent   = static_cast<int32>( placeIndex ) == director.getPlaceIndex();
                const bool       bSelected  = static_cast<int32>( placeIndex ) == _destination;
                const SRGBColor& otherColor = bCurrent ? _partyColor : _goalColor;
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition::fromGround( listPlace[placeIndex]._mapPosition ), kPlaceSize, bSelected ? _targetColor : otherColor );
            }
            return;
        }
        _markers.showStanding( manager, _markerPrefab, director.getGoalPosition(), kGoalSize, _goalColor );
        _markers.showStanding( manager, _markerPrefab, director.getRestPosition(), kRestSize, _restColor );
        const JRPGPlaceDef* const pPlace = director.findPlace();
        if ( pPlace != nullptr )
            _markers.showStanding( manager, _markerPrefab, AbsolutePosition::fromGround( pPlace->_gate ), kGateSize, _targetColor );
        for ( const JRPGFieldNPCDef& npc : director.getNPCList() )
        {
            if ( director.isNPCDone( npc._id ) == false )
                showSprite( manager, AbsolutePosition::fromGround( npc._position ), _npcColor, kStandingYaw, false );
        }
        const AbsolutePosition player      = director.getPlayerPosition();
        const JRPGParty&       party       = director.getParty();
        const size_t           memberCount = static_cast<size_t>( party.getMemberCount() );
        const float32          partyYaw    = director.isInBattle() ? kPartyBattleYaw : _partyYaw;
        for ( size_t memberIndex = 0; memberIndex < memberCount; ++memberIndex )
        {
            const bool   bAlive = party.getMember( static_cast<int32>( memberIndex ) ).isAlive();
            const float3 offset( 0.0f, 0.0f, computeRowOffset( memberIndex, memberCount ) );
            showSprite( manager, player + offset, bAlive ? _partyColor : _fallenColor, partyYaw, bPartyMoving && bAlive );
        }
        if ( director.isInBattle() == false )
            return;
        const vector<JRPGEnemyState>& listEnemy = director.getBattle().getEnemies();
        for ( size_t enemyIndex = 0; enemyIndex < listEnemy.size(); ++enemyIndex )
        {
            if ( listEnemy[enemyIndex].isAlive() == false )
                continue;
            const float3 offset( kBattleDistance, 0.0f, computeRowOffset( enemyIndex, listEnemy.size() ) );
            showSprite( manager, player + offset, static_cast<int32>( enemyIndex ) == _target ? _targetColor : _enemyColor, kEnemyBattleYaw, false );
        }
    }

    bool JRPGViewComponent::updatePartyFacing( const JRPGGameModeComponent& director )
    {
        const float3  player   = director.getPlayerPosition()._value;
        const float3  step     = player - _lastPlayer;
        const float32 distance = step.getLength();
        _lastPlayer            = player;
        const bool bWalked     = MathUtil::kLooseEpsilon < distance && distance < kJumpDistance;
        if ( bWalked )
            _partyYaw = OrientationUtil::computeYaw( step );
        return bWalked && director.getPhase() == JRPGGamePhase::Explore;
    }

    void JRPGViewComponent::showSprite( GameObjectManager& manager, const AbsolutePosition& foot, const SRGBColor& tint, float32 facingYaw, bool bMoving )
    {
        // 색은 머티리얼 인스턴스가 아니라 스프라이트에 건다 — 인스턴스를 바꾸면 도트 텍스처가 빠진다. 실패는 배치가 한 번 알린다.
        GameObject* const pBody = _bodies.showBody( manager, _bodyPrefab, foot, 0.0f );
        if ( pBody == nullptr )
            return;
        SpriteComponent* const pSprite = pBody->getComponent<SpriteComponent>();
        if ( pSprite != nullptr )
            pSprite->setTint( tint );
        // 방향 스프라이트 프리팹이면 카메라에서 본 방향의 클립을 고른다(배치가 방금 회전을 덮었으니 놓은 뒤에 부른다). 아닌 프리팹(등불 길)은 제 애니메이션 그대로다.
        DirectionalSpriteComponent* const pDirectional = pBody->getComponent<DirectionalSpriteComponent>();
        if ( pDirectional != nullptr )
            pDirectional->face( manager, facingYaw, bMoving );
    }
} // namespace sw

#include "JRPGViewComponent.cpp.gen.inl"
