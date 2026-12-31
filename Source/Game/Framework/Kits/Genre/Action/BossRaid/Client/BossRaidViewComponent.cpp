#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/Component/BossRaidGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BossRaidViewComponent
     * @brief 레이드의 클라이언트 쪽입니다. 준비 화면 · 전투 입력을 디렉터에 내고, 공격대 · 보스 · 기둥은 프리팹으로, 바닥 장판 예고는 같은 오브젝트의 인스턴스 메시(`Telegraph`)로 보입니다.
     * @details 장판 타일은 판정(`BossRaidEncounter::isInPattern`)을 격자로 찍어 그리므로 그림과 피해가 어긋나지 않는다. 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "BossRaid", DisplayName = "Boss Raid View", Tooltip = "Client side of a raid: shows the party, boss, pillars and floor telegraphs and sends input to the director" )
    class BossRaidViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kPickThreshold = 0.5f;  ///< 축이 이보다 기울어야 한 칸 옮긴다
        static constexpr float32 kTileSize      = 0.7f;  ///< 장판 타일 크기(m)
        static constexpr float32 kTileHeight    = 0.05f; ///< 장판 타일 두께(m)
        static constexpr float32 kBossScale     = 2.4f;
        static constexpr float32 kMarkerScale   = 0.5f;
        static constexpr float32 kPillarScale   = 1.0f;
        static constexpr float32 kBrokenHeight  = 0.4f; ///< 부서진 부위의 높이 비율
        static constexpr float32 kMvpLift       = 1.5f; ///< 끝난 판의 최우수 선수를 들어 올리는 높이(m)
        static constexpr int32   kTileCapacity  = 1100;

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit BossRaidViewComponent( GameObject& owner );
        ~BossRaidViewComponent() override;

        void onBeginPlay() override;

    private:
        void updateView( GameObjectManager& manager, BossRaidGameModeComponent& director );
        void submitInput( const GameModeInput& input, BossRaidGameModeComponent& director );
        void showRaid( GameObjectManager& manager, const BossRaidGameModeComponent& director );
        void showTelegraph( const BossRaidGameModeComponent& director );
        void updateHUD( const BossRaidGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: moves the player, or steps the preparation rows" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skill 1 Action" )
        hashed_string _skill1Action{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skill 2 Action" )
        hashed_string _skill2Action{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skill 3 Action" )
        hashed_string _skill3Action{};
        PROPERTY( Required, Category = "Input", DisplayName = "Skill 4 Action" )
        hashed_string _skill4Action{};
        PROPERTY( Required, Category = "Input", DisplayName = "Identity Action" )
        hashed_string _identityAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Summon Action" )
        hashed_string _summonAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Potion Action" )
        hashed_string _potionAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Grenade Action" )
        hashed_string _grenadeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Bomb Action" )
        hashed_string _bombAction{};
        PROPERTY( Category = "View", DisplayName = "Fighter Prefab", Required )
        AssetRef<PrefabAsset> _fighterPrefab{};
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Ally Color" )
        SRGBColor _allyColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Boss Color" )
        SRGBColor _bossColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Counter Glow Color" )
        SRGBColor _counterColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Pillar Color" )
        SRGBColor _pillarColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Safe Color" )
        SRGBColor _safeColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Red Color" )
        SRGBColor _redColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Blue Color" )
        SRGBColor _blueColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Green Color" )
        SRGBColor _greenColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Broken Color", Tooltip = "Boss parts that are broken" )
        SRGBColor _brokenColor{};
        PROPERTY( Category = "View", DisplayName = "Part Break Effect", Tooltip = "Object with the VFX component that bursts where a part breaks or is cut off" )
        GameObjectHandle _partBreakBody{};

        PROPERTY( NoSave )
        uint8 _bHeadShownBroken{ SW_FALSE };
        PROPERTY( NoSave )
        uint8 _bTailShownBroken{ SW_FALSE };
        PROPERTY( Watch = "BossRaid.PartBreakEffects", Tooltip = "Part break effects played", NoSave, ReadOnly )
        int32 _partBreakEffects{ 0 };

        PROPERTY( NoSave )
        PrefabViewPool _partyViews;
        PROPERTY( NoSave )
        PrefabViewPool _blockViews;
        PROPERTY( NoSave )
        AxisStepEdge _rowEdge;
        PROPERTY( NoSave )
        AxisStepEdge _valueEdge;
    };

    BossRaidViewComponent::BossRaidViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&BossRaidViewComponent::updateView, &BossRaidViewComponent::submitInput>() )
        , _partyViews{ *this }
        , _blockViews{ *this }
        , _rowEdge{}
        , _valueEdge{}
    {
    }

    BossRaidViewComponent::~BossRaidViewComponent() = default;

    void BossRaidViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _rowEdge.reset();
        _valueEdge.reset();
    }

    void BossRaidViewComponent::updateView( GameObjectManager& manager, BossRaidGameModeComponent& director )
    {
        if ( director.isStarted() == false )
            return;
        dispatchInput( manager, director );
        drawFrame( manager, &BossRaidViewComponent::showRaid, manager, director );
        showTelegraph( director );
        updateHUD( director );
    }

    void BossRaidViewComponent::submitInput( const GameModeInput& input, BossRaidGameModeComponent& director )
    {
        const float2 move = input.getVector2D( _moveAction );
        if ( director.isPreparing() )
        {
            // 위(+y)가 앞 칸이다
            director.moveRow( -_rowEdge.consume( move._y, kPickThreshold ) );
            director.changeRow( _valueEdge.consume( move._x, kPickThreshold ) );
            if ( input.wasActionTriggered( _confirmAction ) )
                director.confirm();
            return;
        }
        director.setMoveInput( move.clampedToLength( 1.0f ) );
        const hashed_string* const arrSkill[] = { &_skill1Action, &_skill2Action, &_skill3Action, &_skill4Action };
        for ( int32 slot = 0; slot < static_cast<int32>( SW_COUNT_OF( arrSkill ) ); ++slot )
        {
            if ( input.wasActionTriggered( *arrSkill[slot] ) )
                director.pressSkill( slot );
        }
        const hashed_string* const arrItem[] = { &_potionAction, &_grenadeAction, &_bombAction };
        for ( int32 slot = 0; slot < static_cast<int32>( SW_COUNT_OF( arrItem ) ); ++slot )
        {
            if ( input.wasActionTriggered( *arrItem[slot] ) )
                director.pressItem( slot );
        }
        if ( input.wasActionTriggered( _identityAction ) )
            director.pressIdentity();
        if ( input.wasActionTriggered( _summonAction ) )
            director.pressSummon();
    }

    void BossRaidViewComponent::showRaid( GameObjectManager& manager, const BossRaidGameModeComponent& director )
    {
        if ( director.isPreparing() )
            return;
        const BossRaidEncounter&         encounter     = director.getEncounter();
        const BossRaidPhase              stage         = encounter.getPhase();
        const bool                       bEnded        = stage == BossRaidPhase::Cleared || stage == BossRaidPhase::Wiped;
        const int32                      mvp           = encounter.findMvpIndex();
        static constexpr auto            kArrColor     = EnumArray<BossRaidColor, SRGBColor BossRaidViewComponent::*>::makeKeyed( {
            {  BossRaidColor::Red,   &BossRaidViewComponent::_redColor},
            { BossRaidColor::Blue,  &BossRaidViewComponent::_blueColor},
            {BossRaidColor::Green, &BossRaidViewComponent::_greenColor},
        } );
        const BossRaidMechanicDef* const pGimmick      = encounter.findGimmick();
        const bool                       bColorGimmick = pGimmick != nullptr && pGimmick->_type == BossRaidMechanicType::Color;

        for ( int32 index = 0; index < static_cast<int32>( encounter.getMembers().size() ); ++index )
        {
            const BossRaidMember& member = encounter.getMembers()[static_cast<size_t>( index )];
            if ( member._health.isAlive() == false && bEnded == false )
                continue;
            const float2    position = director.computeShownMemberPosition( index );
            const float32   lift     = bEnded && index == mvp ? kMvpLift : 0.0f;
            const SRGBColor color    = bColorGimmick ? this->*kArrColor[static_cast<BossRaidColor>( member._color )] : ( index == director.getLocalMember() ? _playerColor : _allyColor );
            (void)_partyViews.show( manager, _fighterPrefab, AbsolutePosition{
                                                                 float3{ position._x, lift, position._y }
            },
                                    float3{ 1.0f, 1.0f, 1.0f }, 0.0f, color );
        }

        // 보스: 몸 + 머리(보는 쪽) + 꼬리(반대쪽). 카운터 창이면 몸이 빛나고, 부서진 부위는 주저앉아 색이 바랜다.
        const float2  boss        = director.computeShownBossPosition();
        const float2  facing      = director.computeShownBossFacing();
        const float32 reach       = BossRaidEncounter::kBossRadius;
        const float2  head        = boss + facing * reach;
        const float2  tail        = boss - facing * reach;
        const bool    bHeadBroken = encounter.isBossZoneBroken( HitZone::High );
        const bool    bTailBroken = encounter.isBossZoneBroken( HitZone::Back );
        (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{ float3::fromHorizontal( boss ) },
                                float3{ kBossScale, kBossScale, kBossScale }, 0.0f, encounter.isCounterWindow() ? _counterColor : _bossColor );
        (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{ float3::fromHorizontal( head ) },
                                float3{ kMarkerScale, bHeadBroken ? kBossScale * kBrokenHeight : kBossScale, kMarkerScale }, 0.0f, bHeadBroken ? _brokenColor : _counterColor );
        (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{ float3::fromHorizontal( tail ) },
                                float3{ kMarkerScale, bTailBroken ? kMarkerScale * kBrokenHeight : kMarkerScale, kMarkerScale }, 0.0f, bTailBroken ? _brokenColor : _bossColor );
        _partBreakEffects += playEffectOnStart( manager, _partBreakBody, AbsolutePosition{ float3::fromHorizontal( head ) }, bHeadBroken, _bHeadShownBroken ) ? 1 : 0;
        _partBreakEffects += playEffectOnStart( manager, _partBreakBody, AbsolutePosition{ float3::fromHorizontal( tail ) }, bTailBroken, _bTailShownBroken ) ? 1 : 0;

        if ( pGimmick == nullptr )
            return;
        for ( int32 index = 0; index < BossRaidEncounter::kPillarCount; ++index )
        {
            const float2 pillar = BossRaidEncounter::computePillarPosition( index );
            SRGBColor    color  = _pillarColor;
            if ( bColorGimmick && index < BossRaidEncounter::kColorCount )
                color = this->*kArrColor[static_cast<BossRaidColor>( index )];
            else if ( pGimmick->_type == BossRaidMechanicType::Position && float2::getDistance( pillar, encounter.getSafeSpot() ) < kPillarScale )
                color = _safeColor;
            (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{ float3::fromHorizontal( pillar ) },
                                    float3{ kPillarScale, kPillarScale, kPillarScale }, 0.0f, color );
        }
    }

    void BossRaidViewComponent::showTelegraph( const BossRaidGameModeComponent& director )
    {
        static const hashed_string    s_telegraphName( "Telegraph" ); // 프레임마다 찾는다
        InstancedMeshComponent* const pMesh = getOwner().findComponentByName<InstancedMeshComponent>( s_telegraphName );
        if ( pMesh == nullptr )
            return;
        vector<InstancedMeshTransform> listTile;
        listTile.reserve( static_cast<size_t>( kTileCapacity ) ); // 끝 크기가 정해져 있다 — 채우는 동안 다시 할당하지 않는다
        const BossRaidEncounter& encounter = director.getEncounter();
        if ( director.isPreparing() == false && encounter.findPattern() != nullptr )
        {
            const int32 half = static_cast<int32>( BossRaidEncounter::kArenaRadius / kTileSize );
            for ( int32 row = -half; row <= half; ++row )
            {
                for ( int32 column = -half; column <= half; ++column )
                {
                    const float2 point{ static_cast<float32>( column ) * kTileSize, static_cast<float32>( row ) * kTileSize };
                    const bool   bFull    = static_cast<int32>( listTile.size() ) >= kTileCapacity;
                    const bool   bOutside = point.getLength() > BossRaidEncounter::kArenaRadius || encounter.isInPattern( point ) == false;
                    if ( bFull || bOutside )
                        continue;
                    InstancedMeshTransform tile;
                    tile._position = float3{ point._x, kTileHeight, point._y };
                    tile._scale    = float3{ kTileSize, kTileHeight, kTileSize };
                    listTile.push_back( tile );
                }
            }
        }
        pMesh->moveInstancesPadded( std::move( listTile ), static_cast<size_t>( kTileCapacity ) ); // 늘 같은 수를 내 배치를 다시 짓지 않는다
    }

    void BossRaidViewComponent::updateHUD( const BossRaidGameModeComponent& director )
    {
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다.
        RunHUDViewModel& hud = ensureHUDViewModel<RunHUDViewModel>();
        if ( director.isPreparing() )
        {
            const string row    = SW_LOCALIZED_MESSAGE( "BossRaid", "PrepareRow" )
                                      .addInteger( "row", director.getRow() + 1 )
                                      .addInteger( "count", static_cast<int32>( director.collectRows().size() ) )
                                      .addKey( "label", director.findRowLabel( director.getRow() ) )
                                      .str();
            const string wallet = SW_LOCALIZED_MESSAGE( "BossRaid", "Wallet" ).addInteger( "level", director.findItemLevel().value_or( 0 ) ).addInteger( "gold", director.findGold().value_or( 0 ) ).str();
            hud.setLines( string{ SW_LOCKEYREF( "BossRaid", "PrepareTitle" ) }, row, wallet );
            return;
        }

        const BossRaidEncounter&  encounter = director.getEncounter();
        const BossRaidMember&     player    = encounter.getMembers()[static_cast<size_t>( director.getLocalMember() )];
        const BossRaidGateDef&    gate      = *encounter.findGate();
        const BossRaidClassDef&   classDef  = director.findCatalog()->getClasses()[static_cast<size_t>( player._classIndex )];
        const HealthStateMachine& boss      = encounter.getBossHealth();
        const string              status    = SW_LOCALIZED_MESSAGE( "BossRaid", "Status" )
                                                  .addKey( "gate", gate._name.c_str() )
                                                  .addInteger( "boss", static_cast<int32>( boss.getHealthRatio() * constant::ratio::kPercent<float32> ) )
                                                  .addInteger( "poise", static_cast<int32>( boss.getPoise() ) )
                                                  .addInteger( "health", static_cast<int32>( player._health.getHealth() ) )
                                                  .addInteger( "identity", static_cast<int32>( player._identity.getFill( classDef._identity ) * constant::ratio::kPercent<float32> ) )
                                                  .addInteger( "summon", static_cast<int32>( encounter.getSummonRatio() * constant::ratio::kPercent<float32> ) )
                                                  .addInteger( "potions", encounter.getPotionCount() )
                                                  .addInteger( "flash", encounter.getGrenadeCount() )
                                                  .addInteger( "bombs", encounter.getBombCount() )
                                                  .addInteger( "revives", encounter.getRevivesLeft() )
                                                  .str();

        vector<string> listSkill;
        for ( int32 slot = 0; slot < static_cast<int32>( player._listCooldown.size() ); ++slot )
        {
            const float32    remaining = player._listCooldown[static_cast<size_t>( slot )].getRemaining();
            LocalizedMessage skill     = remaining > 0.0f ? SW_LOCALIZED_MESSAGE( "BossRaid", "SkillCooling" ) : SW_LOCALIZED_MESSAGE( "BossRaid", "Skill" );
            skill.addInteger( "slot", slot + 1 ).addKey( "name", classDef._listSkill[static_cast<size_t>( slot )]._name.c_str() );
            if ( remaining > 0.0f )
                skill.addInteger( "seconds", static_cast<int32>( remaining ) + 1 );
            listSkill.push_back( skill.str() );
        }

        static constexpr auto            kArrPillarName = EnumArray<BossRaidPillar, const utf8*>::makeKeyed( {
            {BossRaidPillar::North, SW_LOCKEYREF( "BossRaid", "PillarNorth" )},
            { BossRaidPillar::East, SW_LOCKEYREF( "BossRaid",  "PillarEast" )},
            {BossRaidPillar::South, SW_LOCKEYREF( "BossRaid", "PillarSouth" )},
            { BossRaidPillar::West, SW_LOCKEYREF( "BossRaid",  "PillarWest" )},
        } );
        static constexpr auto            kArrColorName  = EnumArray<BossRaidColor, const utf8*>::makeKeyed( {
            {  BossRaidColor::Red, SW_LOCKEYREF( "BossRaid",   "ColorRed" )},
            { BossRaidColor::Blue, SW_LOCKEYREF( "BossRaid",  "ColorBlue" )},
            {BossRaidColor::Green, SW_LOCKEYREF( "BossRaid", "ColorGreen" )},
        } );
        string                           prompt;
        const BossRaidMechanicDef* const pGimmick = encounter.findGimmick();
        if ( pGimmick != nullptr )
        {
            string gimmick;
            switch ( pGimmick->_type )
            {
                case BossRaidMechanicType::Position:
                {
                    gimmick = SW_LOCKEYREF( "BossRaid", "GimmickPosition" );
                    break;
                }
                case BossRaidMechanicType::Order:
                {
                    vector<string> listPillar;
                    for ( const int32 pillar : encounter.getOrder() )
                    {
                        listPillar.push_back( kArrPillarName[static_cast<BossRaidPillar>( pillar )] );
                    }
                    gimmick = SW_LOCALIZED_MESSAGE( "BossRaid", "GimmickOrder" ).addKey( "order", LocalizedMessage::join( " ", listPillar ) ).str();
                    break;
                }
                case BossRaidMechanicType::Color:
                {
                    gimmick = SW_LOCALIZED_MESSAGE( "BossRaid", "GimmickColor" ).addKey( "color", kArrColorName[static_cast<BossRaidColor>( player._color )] ).str();
                    break;
                }
                case BossRaidMechanicType::Stagger:
                {
                    gimmick = SW_LOCKEYREF( "BossRaid", "GimmickStagger" );
                    break;
                }
                case BossRaidMechanicType::Count:
                {
                    break;
                }
            }
            prompt = SW_LOCALIZED_MESSAGE( "BossRaid", "GimmickTimed" ).addKey( "prompt", gimmick ).addInteger( "seconds", static_cast<int32>( encounter.getGimmickRemaining() ) + 1 ).str();
        }
        else if ( encounter.isCounterWindow() )
        {
            prompt = SW_LOCKEYREF( "BossRaid", "CounterWindow" );
        }
        else if ( encounter.isEnraged() )
        {
            prompt = SW_LOCKEYREF( "BossRaid", "Enraged" );
        }
        const string result = director.findResultLine();
        hud.setLines( status, LocalizedMessage::join( "  ", listSkill ), result.empty() ? prompt : result );
    }
} // namespace sw

#include "BossRaidViewComponent.cpp.gen.inl"
