#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/Component/BeastHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        /** @brief 사냥 국면과 괴물 상태에 맞는 안내 글의 현지화 키입니다. 알릴 것이 없으면 빈 글입니다. */
        const utf8* findPromptText( const BeastHuntEncounter& encounter )
        {
            switch ( encounter.getPhase() )
            {
                case BeastHuntPhase::Carve:
                    return SW_LOCKEYREF( "BeastHunt", "PromptCarve" );
                case BeastHuntPhase::Slain:
                    return SW_LOCKEYREF( "BeastHunt", "PromptSlain" );
                case BeastHuntPhase::Captured:
                    return SW_LOCKEYREF( "BeastHunt", "PromptCaptured" );
                case BeastHuntPhase::Failed:
                    return SW_LOCKEYREF( "BeastHunt", "PromptFailed" );
                case BeastHuntPhase::Hunt:
                    break;
            }
            switch ( encounter.getMonsterState() )
            {
                case BeastHuntMonsterState::Fight:
                    return encounter.isWindingUp() ? SW_LOCKEYREF( "BeastHunt", "PromptWindUp" ) : ( encounter.isEnraged() ? SW_LOCKEYREF( "BeastHunt", "PromptEnraged" ) : "" );
                case BeastHuntMonsterState::Flee:
                    return SW_LOCKEYREF( "BeastHunt", "PromptFlee" );
                case BeastHuntMonsterState::Sleep:
                    return SW_LOCKEYREF( "BeastHunt", "PromptSleep" );
                case BeastHuntMonsterState::Trapped:
                    return SW_LOCKEYREF( "BeastHunt", "PromptTrapped" );
                case BeastHuntMonsterState::Mounted:
                    return SW_LOCKEYREF( "BeastHunt", "PromptMounted" );
                case BeastHuntMonsterState::TurfWar:
                    return SW_LOCKEYREF( "BeastHunt", "PromptTurfWar" );
            }
            return "";
        }
    } // namespace

    /**
     * @class BeastHuntViewComponent
     * @brief 수렵의 클라이언트 쪽입니다. 준비 · 사냥 입력을 디렉터에 내고, 사냥꾼 · 동행 · 괴물(머리 · 꼬리) · 함정 · 둥지 · 영역 다툼 상대를 프리팹으로 보입니다.
     * @details 잘린 꼬리는 몸에서 사라지고 떨어진 자리에 놓입니다. 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둡니다.
     */
    REFLECT( Category = "BeastHunt", DisplayName = "Beast Hunt View", Tooltip = "Client side of a hunt: shows the hunter, helpers, beast, trap, nest and rival and sends input to the director" )
    class BeastHuntViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kBodyScale    = 3.0f;
        static constexpr float32 kHeadScale    = 1.2f;
        static constexpr float32 kRivalScale   = 2.5f;
        static constexpr float32 kMarkerScale  = 0.8f;
        static constexpr float32 kFlatHeight   = 0.1f; ///< 함정 · 둥지 표시 두께(m)
        static constexpr float32 kBodyRadius   = 1.5f; ///< 머리 · 꼬리를 몸 가운데에서 두는 거리(m)
        static constexpr float32 kMountLift    = 3.0f; ///< 올라탄 사냥꾼 높이(m)
        static constexpr float32 kGlideLift    = 2.0f; ///< 활공하는 사냥꾼 높이(m)
        static constexpr float32 kDiveDepth    = -0.6f;
        static constexpr float32 kDownScale    = 0.4f; ///< 쓰러진 괴물의 높이 비율
        static constexpr float32 kBrokenHeight = 0.5f; ///< 부서진 머리의 높이 비율
        static constexpr float32 kCellSize     = 1.5f; ///< 말판 한 칸(m)
        static constexpr float32 kCursorStep   = 0.5f; ///< 축이 이보다 기울면 커서가 한 칸 간다
        static constexpr float32 kCellFill     = 0.9f;
        static constexpr float32 kPickedLift   = 0.4f;
        static constexpr float32 kHealthHeight = 0.3f;
        static constexpr float32 kCursorDepth  = 0.2f;
        static constexpr float32 kHalf         = 0.5f;
        static constexpr int32   kWireSegments = 8; ///< 인계선을 그리는 점 수
        static constexpr float32 kWoundScale   = 0.5f;
        static constexpr float32 kWoundLift    = 3.6f; ///< 상처 표시 높이(m, 몸 위)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit BeastHuntViewComponent( GameObject& owner );
        ~BeastHuntViewComponent() override;

    private:
        void updateView( GameObjectManager& manager, BeastHuntGameModeComponent& director );
        void submitInput( const GameModeInput& input, BeastHuntGameModeComponent& director );
        void showHunt( GameObjectManager& manager, const BeastHuntGameModeComponent& director );
        void showBoard( GameObjectManager& manager, const BeastHuntBoard& board );
        void submitBoardInput( const GameModeInput& input, BeastHuntGameModeComponent& director );
        void updateHUD( const BeastHuntGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: walks the hunter" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dodge Action", Tooltip = "Rolls, or holds on while mounted" )
        hashed_string _dodgeAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sharpen Action" )
        hashed_string _sharpenAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Reload Action" )
        hashed_string _reloadAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Trap Action" )
        hashed_string _trapAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Tranquilizer Action" )
        hashed_string _tranqAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Carve Action", Tooltip = "Carves a fallen beast, or cooks the chosen meal at camp" )
        hashed_string _carveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Potion Action" )
        hashed_string _potionAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Weapon Action" )
        hashed_string _weaponAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Armor Action" )
        hashed_string _loadoutAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Meal Action" )
        hashed_string _mealAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Helpers Action" )
        hashed_string _alliesAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Start Action" )
        hashed_string _startAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Focus Action", Tooltip = "Held: focus mode, showing open wounds" )
        hashed_string _focusAction{};
        PROPERTY( Category = "View", DisplayName = "Fighter Prefab", Required )
        AssetRef<PrefabAsset> _fighterPrefab{};
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Hunter Color" )
        SRGBColor _hunterColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Ally Color" )
        SRGBColor _allyColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Beast Color" )
        SRGBColor _beastColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Rage Color" )
        SRGBColor _rageColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Broken Color" )
        SRGBColor _brokenColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Rival Color" )
        SRGBColor _rivalColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Trap Color" )
        SRGBColor _trapColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Nest Color" )
        SRGBColor _nestColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Water Color" )
        SRGBColor _waterColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wound Color" )
        SRGBColor _woundColor{};
        PROPERTY( Category = "View", DisplayName = "Part Break Effect", Tooltip = "Object with the VFX component that bursts where a part breaks or is cut off" )
        GameObjectHandle _partBreakBody{};

        PROPERTY( NoSave )
        uint8 _bHeadShownBroken{ SW_FALSE };
        PROPERTY( NoSave )
        uint8 _bTailShownBroken{ SW_FALSE };
        PROPERTY( Watch = "BeastHunt.PartBreakEffects", Tooltip = "Part break effects played", NoSave, ReadOnly )
        int32 _partBreakEffects{ 0 };

        PROPERTY( NoSave )
        PrefabViewPool _fighterViews;
        PROPERTY( NoSave )
        PrefabViewPool _blockViews;
        PROPERTY( NoSave )
        AxisStepEdge _boardEdgeX;
        PROPERTY( NoSave )
        AxisStepEdge _boardEdgeY;
    };

    BeastHuntViewComponent::BeastHuntViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&BeastHuntViewComponent::updateView, &BeastHuntViewComponent::submitInput>() )
        , _fighterViews{ *this }
        , _blockViews{ *this }
        , _boardEdgeX{}
        , _boardEdgeY{}
    {
    }

    BeastHuntViewComponent::~BeastHuntViewComponent() = default;

    void BeastHuntViewComponent::updateView( GameObjectManager& manager, BeastHuntGameModeComponent& director )
    {
        if ( director.isStarted() == false )
            return;
        dispatchInput( manager, director );
        drawFrame( manager, &BeastHuntViewComponent::showHunt, manager, director );
        updateHUD( director );
    }

    void BeastHuntViewComponent::submitInput( const GameModeInput& input, BeastHuntGameModeComponent& director )
    {
        if ( director.isBoardOpen() )
        {
            submitBoardInput( input, director );
            return;
        }
        if ( director.isPreparing() )
        {
            if ( input.wasActionTriggered( _potionAction ) )
                director.openBoard();
            if ( input.wasActionTriggered( _weaponAction ) )
                director.cycleChoice( BeastHuntChoice::Weapon );
            if ( input.wasActionTriggered( _loadoutAction ) )
                director.cycleChoice( BeastHuntChoice::Loadout );
            if ( input.wasActionTriggered( _mealAction ) )
                director.cycleChoice( BeastHuntChoice::Meal );
            if ( input.wasActionTriggered( _alliesAction ) )
                director.cycleChoice( BeastHuntChoice::Allies );
            if ( input.wasActionTriggered( _carveAction ) )
                director.cookMeal();
            if ( input.wasActionTriggered( _startAction ) )
                director.depart();
            return;
        }
        BeastHuntCommand command;
        command._move     = input.getVector2D( _moveAction ).clampedToLength( 1.0f );
        command._bAttack  = input.wasActionTriggered( _attackAction );
        command._bJump    = input.wasActionTriggered( _jumpAction );
        command._bDodge   = input.wasActionTriggered( _dodgeAction );
        command._bSharpen = input.wasActionTriggered( _sharpenAction );
        command._bReload  = input.wasActionTriggered( _reloadAction );
        command._bTrap    = input.wasActionTriggered( _trapAction );
        command._bTranq   = input.wasActionTriggered( _tranqAction );
        command._bCarve   = input.wasActionTriggered( _carveAction );
        command._bPotion  = input.wasActionTriggered( _potionAction );
        // 준비 칸을 고르는 버튼은 사냥 중에 도구가 된다(패드에 남는 버튼이 없다): 방어구 = 탐지, 무기 = 속성 탄, 식사 = 인계선
        command._bScan    = input.wasActionTriggered( _loadoutAction );
        command._bElement = input.wasActionTriggered( _weaponAction );
        command._bWire    = input.wasActionTriggered( _mealAction );
        command._bFocus   = input.isActionDown( _focusAction );
        director.setCommand( command );
    }

    void BeastHuntViewComponent::submitBoardInput( const GameModeInput& input, BeastHuntGameModeComponent& director )
    {
        // 말판: 걷기 축 = 커서, 공격 = 고르기 · 두기, 회피 = 차례 넘기기, 회복약 = 덮기
        const float2 move  = input.getVector2D( _moveAction );
        const int32  stepX = _boardEdgeX.consume( move._x, kCursorStep );
        const int32  stepY = _boardEdgeY.consume( move._y, kCursorStep );
        if ( stepX != 0 || stepY != 0 )
            director.moveBoardCursor( stepX, stepY );
        if ( input.wasActionTriggered( _attackAction ) )
            director.confirmBoard();
        if ( input.wasActionTriggered( _dodgeAction ) )
            director.endBoardTurn();
        if ( input.wasActionTriggered( _potionAction ) )
            director.closeBoard();
    }

    void BeastHuntViewComponent::showBoard( GameObjectManager& manager, const BeastHuntBoard& board )
    {
        const BeastHuntBoardDef& def       = *board.findDef();
        const float32            origin    = -kHalf * kCellSize * static_cast<float32>( def._size - 1 );
        const auto               showBlock = [&]( int32 x, int32 y, float32 height, const float3& scale, const SRGBColor& color )
        {
            const AbsolutePosition position{
                float3{ origin + kCellSize * static_cast<float32>( x ), height, origin + kCellSize * static_cast<float32>( y ) }
            };
            (void)_blockViews.show( manager, _blockPrefab, position, scale, 0.0f, color );
        };
        for ( int32 cell = 0; cell < def._size * def._size; ++cell )
        {
            const int32 x       = cell % def._size;
            const int32 y       = cell / def._size;
            const int32 terrain = def.findTerrain( x, y );
            SRGBColor   color   = _nestColor;
            if ( terrain > 0 )
                color = _brokenColor;
            else if ( terrain < 0 )
                color = _waterColor;
            showBlock( x, y, 0.0f, float3{ kCellSize * kCellFill, kFlatHeight, kCellSize * kCellFill }, color );
        }
        const optional<int32> selected = board.findSelected();
        for ( size_t index = 0; index < board.getPieces().size(); ++index )
        {
            const BeastHuntBoardPiece& piece = board.getPieces()[index];
            if ( piece._health <= 0 )
                continue;
            const bool       bHunter = def._listPlacement[index]._side == BeastHuntBoardSide::Hunter;
            const float32    lift    = selected == static_cast<int32>( index ) ? kPickedLift : kFlatHeight;
            const SRGBColor& color   = bHunter ? _hunterColor : _beastColor;
            showBlock( piece._x, piece._y, lift, float3{ kMarkerScale, kMarkerScale * static_cast<float32>( piece._health ) * kHealthHeight, kMarkerScale }, color );
        }
        showBlock( board.getCursorX(), board.getCursorY(), kFlatHeight, float3{ kCellSize, kFlatHeight, kCellSize * kCursorDepth }, _trapColor );
    }

    void BeastHuntViewComponent::showHunt( GameObjectManager& manager, const BeastHuntGameModeComponent& director )
    {
        if ( director.isBoardOpen() )
            showBoard( manager, director.getBoard() );
        if ( director.isEncounterOpen() == false )
            return;
        const BeastHuntEncounter&        encounter = director.getEncounter();
        const BeastHuntMonsterDef* const pDef      = encounter.findMonster();
        const auto                       place     = []( const float2& point, float32 height )
        {
            return AbsolutePosition{
                float3{ point._x, height, point._y }
            };
        };
        const auto showBlock = [&]( const float2& point, const float3& scale, const SRGBColor& color )
        { (void)_blockViews.show( manager, _blockPrefab, place( point, 0.0f ), scale, 0.0f, color ); };

        float32 lift = 0.0f;
        if ( encounter.getMonsterState() == BeastHuntMonsterState::Mounted )
            lift = kMountLift;
        else if ( encounter.isGliding() )
            lift = kGlideLift;
        else if ( encounter.isDiving() )
            lift = kDiveDepth;
        (void)_fighterViews.show( manager, _fighterPrefab, place( encounter.getHunterPosition(), lift ), float3{ 1.0f, 1.0f, 1.0f }, 0.0f, _hunterColor );
        for ( const BeastHuntAlly& ally : encounter.getAllies() )
        {
            if ( ally._health.isAlive() )
                (void)_fighterViews.show( manager, _fighterPrefab, place( ally._position, 0.0f ), float3{ 1.0f, 1.0f, 1.0f }, 0.0f, _allyColor );
        }

        for ( const BeastHuntWaterDef& water : director.findCatalog()->getWaterPools() )
        {
            showBlock( float2{ water._x, water._z }, float3{ water._radius * 2.0f, kFlatHeight, water._radius * 2.0f }, _waterColor );
        }
        // 둥지 · 함정
        showBlock( float2{ pDef->_nestX, pDef->_nestZ }, float3{ kBodyScale, kFlatHeight, kBodyScale }, _nestColor );
        if ( encounter.isTrapPlaced() )
            showBlock( encounter.getTrapPosition(), float3{ kHeadScale, kFlatHeight, kHeadScale }, _trapColor );

        // 괴물: 몸 + 머리(보는 쪽) + 꼬리(반대쪽). 누웠거나 자거나 토벌됐으면 납작해진다
        const float2&   quarry       = encounter.getMonsterPosition();
        const float2&   facing       = encounter.getMonsterFacing();
        const bool      bDown        = encounter.isToppled() || encounter.getMonsterState() == BeastHuntMonsterState::Sleep || encounter.getMonsterHealth().isAlive() == false;
        const float32   height       = bDown ? kBodyScale * kDownScale : kBodyScale;
        const SRGBColor body         = encounter.isEnraged() ? _rageColor : _beastColor;
        const bool      bHeadBroken  = encounter.getStrike().isZoneBroken( pDef->_strike, HitZone::Front );
        const bool      bTailSevered = encounter.countSeveredParts() > 0;
        showBlock( quarry, float3{ kBodyScale, height, kBodyScale }, body );
        showBlock( quarry + facing * kBodyRadius, float3{ kHeadScale, bHeadBroken ? height * kBrokenHeight : height, kHeadScale }, bHeadBroken ? _brokenColor : body );
        if ( bTailSevered == false )
            showBlock( quarry - facing * kBodyRadius, float3{ kMarkerScale, kMarkerScale, kMarkerScale }, body );
        else
            showBlock( encounter.getTailPosition(), float3{ kMarkerScale, kFlatHeight, kMarkerScale }, _brokenColor );
        _partBreakEffects += playEffectOnStart( manager, _partBreakBody, place( quarry + facing * kBodyRadius, kHeadScale ), bHeadBroken, _bHeadShownBroken ) ? 1 : 0;
        _partBreakEffects += playEffectOnStart( manager, _partBreakBody, place( quarry - facing * kBodyRadius, kMarkerScale ), bTailSevered, _bTailShownBroken ) ? 1 : 0;
        if ( encounter.isRivalPresent() )
            showBlock( encounter.getRivalPosition(), float3{ kRivalScale, kRivalScale, kRivalScale }, _rivalColor );
        if ( encounter.isHeavyDropped() )
            showBlock( encounter.getHeavyPosition(), float3{ kHeadScale, kMarkerScale, kHeadScale }, _trapColor );
        if ( encounter.getTripwireState() != BeastHuntTripwireState::None )
            showBlock( encounter.getWireStart(), float3{ kFlatHeight, kMarkerScale, kFlatHeight }, _trapColor );
        if ( encounter.getTripwireState() == BeastHuntTripwireState::Armed )
        {
            const float2 span = encounter.getWireEnd() - encounter.getWireStart();
            for ( int32 segment = 1; segment <= kWireSegments; ++segment )
            {
                showBlock( encounter.getWireStart() + span * ( static_cast<float32>( segment ) / static_cast<float32>( kWireSegments ) ), float3{ kFlatHeight, kFlatHeight, kFlatHeight }, _trapColor );
            }
        }
        // 탐지 장치는 순찰길을 보여 준다
        if ( encounter.isScanning() )
        {
            for ( const BeastHuntWaypointDef& waypoint : pDef->_listWaypoint )
            {
                showBlock( float2{ waypoint._x, waypoint._z }, float3{ kMarkerScale, kFlatHeight, kMarkerScale }, _rivalColor );
            }
        }
        if ( encounter.isFocusing() == false )
            return;
        // 집중 모드: 열린 상처 위에 표시를 띄운다
        const StrikeRules& strike = pDef->_strike;
        for ( size_t index = 0; index < strike._listPart.size() && index < encounter.getStrike().getParts().size(); ++index )
        {
            if ( encounter.getStrike().getParts()[index].isWoundOpen() == false )
                continue;
            const HitZone zone  = strike._listPart[index]._zone;
            const float32 along = zone == HitZone::Front ? kBodyRadius : ( zone == HitZone::Back ? -kBodyRadius : 0.0f );
            (void)_blockViews.show( manager, _blockPrefab, place( quarry + facing * along, kWoundLift ),
                                    float3{ kWoundScale, kWoundScale, kWoundScale }, 0.0f, _woundColor );
        }
    }

    void BeastHuntViewComponent::updateHUD( const BeastHuntGameModeComponent& director )
    {
        const BeastHuntCatalog* const pCatalog = director.findCatalog();
        RunHUDViewModel&              hud      = ensureHUDViewModel<RunHUDViewModel>();
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 부위 · 속성 약점은 데이터의 id 그대로다.
        if ( director.isBoardOpen() )
        {
            const BeastHuntBoard& board  = director.getBoard();
            const string          score  = SW_LOCALIZED_MESSAGE( "BeastHunt", "BoardScore" )
                                               .addInteger( "hunter", board.getPoints( BeastHuntBoardSide::Hunter ) )
                                               .addInteger( "beast", board.getPoints( BeastHuntBoardSide::Beast ) )
                                               .addInteger( "victory", pCatalog->getBoard()._victory )
                                               .str();
            const utf8*           pState = SW_LOCKEYREF( "BeastHunt", "BoardHelp" );
            if ( board.getResult() == MatchResult::Win )
                pState = SW_LOCKEYREF( "BeastHunt", "BoardWon" );
            else if ( board.getResult() == MatchResult::Lose )
                pState = SW_LOCKEYREF( "BeastHunt", "BoardLost" );
            hud.setLines( string{ SW_LOCKEYREF( "BeastHunt", "BoardTitle" ) }, score, string{ pState } );
            return;
        }
        if ( director.isPreparing() )
        {
            const BeastHuntBuild& build = director.getBuild();
            const auto&           meal  = pCatalog->getMeals()[static_cast<size_t>( build._meal )];
            const BeastHuntCamp&  camp  = director.getCamp();
            const string          gear  = SW_LOCALIZED_MESSAGE( "BeastHunt", "PrepareGear" )
                                              .addKey( "weapon", pCatalog->getWeapons()[static_cast<size_t>( build._weapon )]._name.c_str() )
                                              .addKey( "armor", pCatalog->getLoadouts()[static_cast<size_t>( build._loadout )]._name.c_str() )
                                              .str();
            vector<string>        listParty;
            listParty.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "PrepareParty" ).addKey( "meal", meal._name.c_str() ).addInteger( "allies", build._allies ).str() );
            if ( camp.isMealReady( meal ) == false )
                listParty.push_back( SW_LOCKEYREF( "BeastHunt", "PrepareNeedsCooking" ) );
            vector<string> listTitle;
            listTitle.push_back( SW_LOCKEYREF( "BeastHunt", "PrepareTitle" ) );
            if ( pCatalog->getSeasons().empty() == false )
                listTitle.push_back( pCatalog->getSeasons()[static_cast<size_t>( camp.findSeasonIndex( *pCatalog ) )]._name.c_str() );
            hud.setLines( LocalizedMessage::join( "  ", listTitle ), gear, LocalizedMessage::join( "  ", listParty ) );
            return;
        }

        const BeastHuntEncounter&  encounter = director.getEncounter();
        const BeastHuntMonsterDef& monster   = *encounter.findMonster();
        vector<string>             listStatus;
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "Status" )
                                  .addKey( "monster", monster._name.c_str() )
                                  .addInteger( "percent", static_cast<int32>( encounter.getMonsterHealth().getHealthRatio() * constant::ratio::kPercent<float32> ) )
                                  .addInteger( "health", static_cast<int32>( encounter.getHunterHealth().getHealth() ) )
                                  .addInteger( "faints", encounter.getFaints() )
                                  .addInteger( "limit", pCatalog->getRules()._faints )
                                  .str() );
        if ( encounter.getStunRemaining() > 0.0f )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "Stun" ).addInteger( "seconds", static_cast<int32>( encounter.getStunRemaining() ) + 1 ).str() );
        if ( encounter.isDiving() )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "Breath" ).addInteger( "breath", static_cast<int32>( encounter.getBreath() ) ).str() );

        vector<string>                   listSupply;
        const BeastHuntElementDef* const pElement = encounter.findElement();
        if ( encounter.getHeavyAmmo() > 0 )
        {
            listSupply.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "SupplyHeavy" ).addKey( "name", monster._heavy._name.c_str() ).addInteger( "ammo", encounter.getHeavyAmmo() ).str() );
        }
        else if ( pElement != nullptr )
        {
            listSupply.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "SupplyElement" )
                                      .addKey( "element", pElement->_name.c_str() )
                                      .addInteger( "ammo", encounter.getAmmo() )
                                      .addInteger( "reserve", encounter.getElementAmmo() )
                                      .addInteger( "gauge", static_cast<int32>( encounter.getElementGauge() ) )
                                      .addInteger( "threshold", static_cast<int32>( encounter.getElementThreshold() ) )
                                      .str() );
        }
        else if ( encounter.findWeapon()->isRanged() )
        {
            listSupply.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "SupplyAmmo" ).addInteger( "ammo", encounter.getAmmo() ).addInteger( "reserve", encounter.getReserve() ).str() );
        }
        else
        {
            listSupply.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "SupplySharpness" ).addInteger( "sharpness", encounter.getSharpness() ).str() );
        }
        listSupply.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "SupplyItems" )
                                  .addInteger( "traps", encounter.getTraps() )
                                  .addInteger( "tranq", encounter.getTranqBombs() )
                                  .addInteger( "potions", encounter.getPotions() )
                                  .addInteger( "wires", encounter.getWires() )
                                  .addInteger( "loot", static_cast<int32>( encounter.getHaul().size() ) )
                                  .str() );
        // 탐지 장치를 켠 동안 안내 줄은 약점을 읽어 준다(부위 육질 · 속성 · 뗄 수 있는 부위)
        vector<string> listWeakness;
        if ( encounter.isScanning() )
        {
            listWeakness.push_back( SW_LOCKEYREF( "BeastHunt", "Weakness" ) );
            for ( const BodyPartDef& part : monster._strike._listPart )
            {
                LocalizedMessage weak = part._severHealth > 0.0f ? SW_LOCALIZED_MESSAGE( "BeastHunt", "WeakPartSever" ) : SW_LOCALIZED_MESSAGE( "BeastHunt", "WeakPart" );
                listWeakness.push_back( weak.addText( "part", part._name.c_str() ).addInteger( "percent", static_cast<int32>( part._damageScale * constant::ratio::kPercent<float32> ) ).str() );
            }
            for ( const BeastHuntWeaknessDef& element : monster._listWeakness )
            {
                listWeakness.push_back( SW_LOCALIZED_MESSAGE( "BeastHunt", "WeakPart" ).addText( "part", element._element.c_str() ).addInteger( "percent", static_cast<int32>( element._scale * constant::ratio::kPercent<float32> ) ).str() );
            }
        }
        hud.setLines( LocalizedMessage::join( "  ", listStatus ), LocalizedMessage::join( "  ", listSupply ),
                      encounter.isScanning() ? LocalizedMessage::join( " ", listWeakness ) : string{ findPromptText( encounter ) } );
    }
} // namespace sw

#include "BeastHuntViewComponent.cpp.gen.inl"
