#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/PrefabViewPoolSet.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Client/ActionPlatformerHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 플레이어나 한 적 패턴의 모습입니다(`ActionPlatformerViewComponent::_listBodyVisual` 의 한 줄). */
    REFLECT()
    struct ActionPlatformerBodyVisual
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Pattern", Tooltip = "Enemy pattern id this look belongs to; empty = the player" )
        hashed_string _patternID{};
        PROPERTY( DisplayName = "Prefab", Required, Tooltip = "Prefab whose mesh is drawn; it faces the walking side" )
        AssetRef<PrefabAsset> _prefab{};
        PROPERTY( DisplayName = "Scale", Tooltip = "Scale on top of the prefab's own size", Meta = "Shape=None" )
        float3 _scale{ 1.0f, 1.0f, 1.0f };
        PROPERTY( DisplayName = "Offset Y", Tooltip = "Added to the middle of the body; minus the half height for a prefab whose origin is at its feet", Units = m )
        float32 _offsetY{ 0.0f };
        PROPERTY( DisplayName = "Color" )
        SRGBColor _color{};
    };

    /**
     * @class ActionPlatformerViewComponent
     * @brief `Move` 두 축과 점프 · 글라이드 · 갈고리 · 드릴 · 사격을 누른 채인지, 대시 · 공격 · 패리를 눌렀는지, 겨눈 쪽(방향 입력, 없으면 포인터)을 프레임마다 디렉터 입력 명령으로 넘기고 스테이지 · 적 · 탄을 그립니다.
     */
    REFLECT( Category = "ActionPlatformer", DisplayName = "Action Platformer Avatar",
             Tooltip = "Client side of an ActionPlatformer stage: sends input commands to the Action Platformer Game Mode on the same object and draws the stage" )
    class ActionPlatformerViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup      = TickGroup::PostUpdate;
        static constexpr int32     kChainLinkCount = 6;
        static constexpr int32     kChoiceCount    = 3;

        explicit ActionPlatformerViewComponent( GameObject& owner );
        ~ActionPlatformerViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 스테이지를 그립니다. */
        void updateAvatar( GameObjectManager& manager, ActionPlatformerGameModeComponent& director );
        void submitInput( const GameModeInput& input, ActionPlatformerGameModeComponent& director );
        /** @brief 액션이 지정됐고 누른 채이면 SW_TRUE 입니다. */
        static uint8 getHeld( const GameModeInput& input, const hashed_string& action );
        /** @brief 액션이 지정됐고 이번 프레임에 눌렀으면 SW_TRUE 입니다. */
        static uint8 getTriggered( const GameModeInput& input, const hashed_string& action );
        /** @brief 이번 프레임에 눌렀으면 @p press 비트, 아니면 0 입니다. */
        static ActionPlatformerPress getPress( const GameModeInput& input, const hashed_string& action, ActionPlatformerPress press );
        /** @brief 스테이지를 보입니다. 타일 · 플레이어 자리는 절대 자리다. */
        void showStage( const ActionPlatformerGameModeComponent& director, GameObjectManager& manager );
        /** @brief 플레이어와 적을 보입니다. 모습(`_listBodyVisual`)을 적지 않은 몸은 상자다. */
        void showBodies( const ActionPlatformerGameModeComponent& director, GameObjectManager& manager );
        /** @brief 패턴 @p patternID(플레이어는 빈 이름)의 모습입니다. 적지 않았으면 nullptr 입니다. */
        const ActionPlatformerBodyVisual* findBodyVisual( const hashed_string& patternID ) const;
        /** @brief 모습 @p visual 하나를 몸 가운데 @p position 에 @p facing(−1 · 1) 쪽을 보게 보입니다. */
        void showVisual( GameObjectManager& manager, const ActionPlatformerBodyVisual& visual, const float2& position, int32 facing, const SRGBColor& color );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: X runs the body, Y climbs, drops through platforms and aims the dash (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Category = "Input", DisplayName = "Dash Action", Tooltip = "InputMap action that dashes (trigger Pressed); empty = no dash input" )
        hashed_string _dashAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action held to jump (required, trigger Down - the game mode finds the press edge)" )
        hashed_string _jumpAction{};
        PROPERTY( Category = "Input", DisplayName = "Glide Action", Tooltip = "InputMap action held to glide; empty = the stage has no glide input" )
        hashed_string _glideAction{};
        PROPERTY( Category = "Input", DisplayName = "Grapple Action", Tooltip = "InputMap action held to grapple (trigger Down - the game mode finds the press edge that hooks the nearest grapple point); empty = no grapple input" )
        hashed_string _grappleAction{};
        PROPERTY( Category = "Input", DisplayName = "Drill Action", Tooltip = "InputMap action held to dig into dirt; empty = no drill input" )
        hashed_string _drillAction{};
        PROPERTY( Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action that swings the combo; empty = no melee input" )
        hashed_string _attackAction{};
        PROPERTY( Category = "Input", DisplayName = "Parry Action", Tooltip = "InputMap action that opens the parry window; empty = no parry input" )
        hashed_string _parryAction{};
        PROPERTY( Category = "Input", DisplayName = "Switch Weapon Action", Tooltip = "InputMap action that swaps between the two combos; empty = no switch input" )
        hashed_string _switchAction{};
        PROPERTY( Category = "Input", DisplayName = "Aim Action", Tooltip = "InputMap action held to slow time while aiming; empty = no aim input" )
        hashed_string _aimAction{};
        PROPERTY( Category = "Input", DisplayName = "Aim Direction Action", Tooltip = "InputMap 2D action that points melee, shots and bolt spells (its X also turns the player); empty = they go where the player looks" )
        hashed_string _aimDirectionAction{};
        PROPERTY( Category = "Input", DisplayName = "Aim Camera", Tooltip = "Fixed camera the pointer is read through: while the aim direction is neutral, melee, shots and bolt spells go toward the pointer on the stage plane; empty = no pointer aim" )
        GameObjectHandle _aimCameraObject{};
        PROPERTY( Category = "Input", DisplayName = "Eat Action", Tooltip = "InputMap action that eats a food of the rogue run (trigger Pressed); empty = no eat input" )
        hashed_string _eatAction{};
        PROPERTY( Category = "Input", DisplayName = "Fire Action", Tooltip = "InputMap action held to fire the gun; empty = no gun input" )
        hashed_string _fireAction{};
        PROPERTY( Category = "Input", DisplayName = "Spell Action", Tooltip = "InputMap action that casts the run's spell; empty = no spell input" )
        hashed_string _spellAction{};
        PROPERTY( Category = "Input", DisplayName = "Choice 1 Action", Tooltip = "InputMap action that picks the first choice of a rogue run; empty = no choice input" )
        hashed_string _choice1Action{};
        PROPERTY( Category = "Input", DisplayName = "Choice 2 Action", Tooltip = "InputMap action that picks the second choice" )
        hashed_string _choice2Action{};
        PROPERTY( Category = "Input", DisplayName = "Choice 3 Action", Tooltip = "InputMap action that picks the third choice" )
        hashed_string _choice3Action{};
        PROPERTY( Category = "View", DisplayName = "Cube Prefab", Required, Tooltip = "1 m cube stretched into the tiles, the player and the goal post" )
        AssetRef<PrefabAsset> _cubePrefab{};
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required, Tooltip = "1 m diameter sphere scaled to a secret" )
        AssetRef<PrefabAsset> _spherePrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Tile Color" )
        SRGBColor _tileColor{};
        PROPERTY( Category = "View", DisplayName = "Platform Thickness", Tooltip = "Height of the slab that shows a one-way platform, drawn under the top of its tile", Min = 0.01, Units = m )
        float32 _platformThickness{ 0.25f };
        PROPERTY( Category = "View", DisplayName = "Secret Radius", Min = 0.01, Units = m, Meta = "Shape=None" )
        float32 _secretRadius{ 0.25f };
        PROPERTY( Required, Category = "View", DisplayName = "Secret Color" )
        SRGBColor _secretColor{};
        PROPERTY( Category = "View", DisplayName = "Player Half Extent", Units = m, Meta = "Shape=None" )
        float3 _playerHalfExtent{ 0.35f, 0.45f, 0.35f };
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Category = "View", DisplayName = "Cutscene Center", Tooltip = "World position of the middle of the cutscene art", Units = m, Meta = "Shape=None" )
        float2 _cutsceneCenter{ 12.0f, 7.0f };
        PROPERTY( Category = "View", DisplayName = "Cutscene Pixel Size", Min = 0.05, Units = m )
        float32 _cutscenePixel{ 0.3f };
        PROPERTY( Category = "View", DisplayName = "Goal Height", Min = 0.01, Units = m )
        float32 _goalHeight{ 4.0f };
        PROPERTY( Category = "View", DisplayName = "Goal Width", Min = 0.01, Units = m )
        float32 _goalWidth{ 0.1f };
        PROPERTY( Required, Category = "View", DisplayName = "Goal Color" )
        SRGBColor _goalColor{};
        PROPERTY( Category = "View", DisplayName = "Enemy Half Extent", Units = m, Meta = "Shape=None" )
        float3 _enemyHalfExtent{ 0.4f, 0.45f, 0.4f };
        PROPERTY( Category = "View", DisplayName = "Enemy Color", Tooltip = "Color of the enemies of a fighting stage" )
        SRGBColor _enemyColor{};
        PROPERTY( Category = "View", DisplayName = "Projectile Radius", Min = 0.01, Units = m, Meta = "Shape=None" )
        float32 _projectileRadius{ 0.12f };
        PROPERTY( Category = "View", DisplayName = "Projectile Color", Tooltip = "Color of the shots on screen" )
        SRGBColor _projectileColor{};
        PROPERTY( Category = "View", DisplayName = "Strike Color", Tooltip = "Player color while a move's active frames run" )
        SRGBColor _strikeColor{};
        PROPERTY( Category = "View", DisplayName = "Body Visuals", Tooltip = "Looks of the player (empty pattern) and of enemy patterns; a body without a look is drawn as a box" )
        vector<ActionPlatformerBodyVisual> _listBodyVisual{};
        PROPERTY( Category = "View", DisplayName = "Aim Marker Distance", Tooltip = "Distance of the aim marker from the player (drawn only with an Aim Direction Action or an Aim Camera)", Min = 0.1, Units = m )
        float32 _aimMarkerDistance{ 1.4f };

        PROPERTY( NoSave )
        PrefabViewPool _cubeViews;
        PROPERTY( NoSave )
        PrefabViewPool _secretViews;
        PROPERTY( NoSave )
        PrefabViewPoolSet _bodyViews; ///< `_listBodyVisual` 의 프리팹마다
        PROPERTY( NoSave )
        IdentityToken _tileRevision; ///< `_listTileRun` 를 만든 때의 `PlatformTileMap::getRevision` — 같으면 타일을 다시 훑지 않는다
        PROPERTY( NoSave )
        vector<float4> _listTileRun; ///< 가로로 이어진 벽 · 발판 타일 한 줄마다 (가운데 x, 가운데 y, 폭, 높이)
    };

    ActionPlatformerViewComponent::ActionPlatformerViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ActionPlatformerViewComponent::updateAvatar, &ActionPlatformerViewComponent::submitInput>() )
        , _cubeViews{ *this }
        , _secretViews{ *this }
        , _bodyViews{ *this }
        , _tileRevision{}
        , _listTileRun{}
    {
    }

    ActionPlatformerViewComponent::~ActionPlatformerViewComponent() = default;

    void ActionPlatformerViewComponent::updateAvatar( GameObjectManager& manager, ActionPlatformerGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &ActionPlatformerViewComponent::showStage, director, manager );
        if ( director.isRogue() ) // HUD 뷰모델은 갈림길 판에서만 만든다
            ensureHUDViewModel<ActionPlatformerHUDViewModel>().show( director );
    }

    void ActionPlatformerViewComponent::submitInput( const GameModeInput& input, ActionPlatformerGameModeComponent& director )
    {
        ActionPlatformerPlayerCommand command;
        command._move         = input.getVector2D( _moveAction );
        command._bJumpHeld    = input.isActionDown( _jumpAction ) ? SW_TRUE : SW_FALSE;
        command._bGlideHeld   = getHeld( input, _glideAction );
        command._bGrappleHeld = getHeld( input, _grappleAction );
        command._bDrillHeld   = getHeld( input, _drillAction );
        command._bFireHeld    = getHeld( input, _fireAction );
        command._bAimHeld     = getHeld( input, _aimAction );
        command._presses      = getPress( input, _attackAction, ActionPlatformerPress::Attack ) | getPress( input, _parryAction, ActionPlatformerPress::Parry ) |
                                getPress( input, _switchAction, ActionPlatformerPress::Switch ) | getPress( input, _spellAction, ActionPlatformerPress::Cast ) |
                                getPress( input, _dashAction, ActionPlatformerPress::Dash ) | getPress( input, _eatAction, ActionPlatformerPress::Eat );
        if ( _aimDirectionAction.empty() == false )
            command._aim = input.getVector2D( _aimDirectionAction );
        // 방향 입력이 없으면 몸에서 포인터 쪽을 겨눈다. 무대는 씬의 x · y 평면이다.
        float3     pointer{};
        const bool bPointerAim = command._aim == float2{} && _aimCameraObject.isValid() && input.tryGetCursorPoint( _aimCameraObject, float3::UnitZ, pointer );
        if ( bPointerAim )
            command._aim = ( float2{ pointer._x, pointer._y } - director.getPlayerPosition() ).normalizedOr( float2{}, MathUtil::kLooseEpsilon );
        const hashed_string* const arrChoiceAction[kChoiceCount] = { &_choice1Action, &_choice2Action, &_choice3Action };
        for ( int32 slot = 0; slot < kChoiceCount; ++slot )
        {
            if ( getTriggered( input, *arrChoiceAction[slot] ) == SW_TRUE )
                command._choice = static_cast<uint8>( slot + 1 );
        }
        // 판이 끝났으면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        (void)director.submitPlayerInput( command );
    }

    uint8 ActionPlatformerViewComponent::getHeld( const GameModeInput& input, const hashed_string& action )
    {
        return input.isActionDown( action ) ? SW_TRUE : SW_FALSE; // 비운 액션은 이 판에 없는 입력이다
    }

    uint8 ActionPlatformerViewComponent::getTriggered( const GameModeInput& input, const hashed_string& action )
    {
        return input.wasActionTriggered( action ) ? SW_TRUE : SW_FALSE;
    }

    ActionPlatformerPress ActionPlatformerViewComponent::getPress( const GameModeInput& input, const hashed_string& action, ActionPlatformerPress press )
    {
        return getTriggered( input, action ) == SW_TRUE ? press : ActionPlatformerPress::None;
    }

    const ActionPlatformerBodyVisual* ActionPlatformerViewComponent::findBodyVisual( const hashed_string& patternID ) const
    {
        for ( const ActionPlatformerBodyVisual& visual : _listBodyVisual )
        {
            if ( visual._patternID == patternID )
                return &visual;
        }
        return nullptr;
    }

    void ActionPlatformerViewComponent::showVisual( GameObjectManager& manager, const ActionPlatformerBodyVisual& visual, const float2& position, int32 facing, const SRGBColor& color )
    {
        const float32 yaw = OrientationUtil::computeYaw( float3{ static_cast<float32>( facing ), 0.0f, 0.0f } );
        (void)_bodyViews.show( manager, visual._prefab, AbsolutePosition{ float3( position._x, position._y + visual._offsetY, 0.0f ) }, visual._scale, yaw, color );
    }

    void ActionPlatformerViewComponent::showBodies( const ActionPlatformerGameModeComponent& director, GameObjectManager& manager )
    {
        const float2                                  position    = director.getPlayerPosition();
        const ActionPlatformerCombatSimulation* const pCombat     = director.findCombat();
        bool                                          bMoveActive = false;
        if ( pCombat != nullptr )
            bMoveActive = pCombat->getTimeline().isPlaying() && pCombat->getTimeline().getPhase() == MovePhase::Active;
        const ActionPlatformerBodyVisual* const pPlayerVisual = findBodyVisual( hashed_string{} );
        if ( pPlayerVisual != nullptr )
            showVisual( manager, *pPlayerVisual, position, director.getPlayerFacing(), bMoveActive ? _strikeColor : pPlayerVisual->_color );
        else
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3::fromPlanar( position ) }, _playerHalfExtent * 2.0f, 0.0f, bMoveActive ? _strikeColor : _playerColor );
        for ( const ActionPlatformerGameModeComponent::Enemy& enemy : director.getEnemies() )
        {
            if ( enemy._bAlive == SW_FALSE )
                continue;
            const ActionPlatformerBodyVisual* const pVisual = findBodyVisual( enemy._patternID );
            if ( pVisual != nullptr )
                showVisual( manager, *pVisual, enemy._position, enemy._brain.getFacing(), pVisual->_color );
            else
                (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3::fromPlanar( enemy._position ) }, _enemyHalfExtent * 2.0f, 0.0f, _enemyColor );
        }
        const bool bShowsAim = _aimDirectionAction.empty() == false || _aimCameraObject.isValid();
        if ( bShowsAim )
        {
            const float2 marker = position + director.computeAim() * _aimMarkerDistance;
            (void)_secretViews.show( manager, _spherePrefab, AbsolutePosition{ float3::fromPlanar( marker ) }, float3{ _projectileRadius }, 0.0f, _strikeColor );
        }
    }

    void ActionPlatformerViewComponent::showStage( const ActionPlatformerGameModeComponent& director, GameObjectManager& manager )
    {
        // 화면은 x 오른쪽 · y 위 평면이다(카메라가 -Z 에서 본다). 가로로 이어진 타일은 상자 하나로 보인다.
        const PlatformTileMap& map  = director.getTileMap();
        const float32          size = map.getTileSize();
        // 지도는 스테이지를 열 때만 바뀌므로 줄 목록은 토큰이 바뀔 때만 다시 만든다. show 는 프레임마다 부른다(색 걸기 계약: MaterialTintCache::apply).
        if ( _tileRevision != map.getRevision() )
        {
            _listTileRun.clear();
            for ( int32 y = 0; y < map.getHeight(); ++y )
            {
                for ( int32 x = 0; x < map.getWidth(); ++x )
                {
                    const PlatformTile tile = map.getTile( x, y );
                    if ( tile != PlatformTile::Solid && tile != PlatformTile::OneWay )
                        continue;
                    int32 endX = x + 1;
                    while ( endX < map.getWidth() && map.getTile( endX, y ) == tile )
                    {
                        ++endX;
                    }
                    const float32 width = static_cast<float32>( endX - x ) * size;
                    // 발판은 칸 윗면에 붙은 얇은 판으로 그린다 — 밟는 높이는 벽과 같다.
                    const float32 height = tile == PlatformTile::OneWay ? _platformThickness : size;
                    _listTileRun.push_back( float4( map.getTileLeft( x ) + width * 0.5f, map.getTileBottom( y ) + size - height * 0.5f, width, height ) );
                    x = endX - 1; // 반복문의 `++x` 가 다음 칸을 본다
                }
            }
            _tileRevision = map.getRevision();
        }
        for ( const float4& run : _listTileRun )
        {
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( run._x, run._y, 0.0f ) }, float3( run._z, run._w, size ), 0.0f, _tileColor );
        }
        const float2                                  position = director.getPlayerPosition();
        const float32                                 goalX    = director.getGoalX();
        const ActionPlatformerCombatSimulation* const pCombat  = director.findCombat();
        showBodies( director, manager );
        if ( director.isRogue() == false ) // 갈림길의 방은 골 없이 적을 다 쓰러뜨려 지난다
            (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( goalX, _goalHeight * 0.5f, 0.0f ) }, float3( _goalWidth, _goalHeight, _goalWidth ), 0.0f, _goalColor );

        const ActionCutsceneDef* pCutscene = director.findCutscene();
        const optional<int32>    panel     = director.findCutscenePanel();
        if ( pCutscene != nullptr && panel.has_value() )
        {
            const vector<ActionRoomRowDef>& listRow = pCutscene->_listPanel[static_cast<size_t>( *panel )]._listRow;
            for ( size_t row = 0; row < listRow.size(); ++row )
            {
                const string& pixels = listRow[row]._tiles;
                for ( size_t column = 0; column < pixels.size(); ++column )
                {
                    const ActionCutscenePaletteColorDef* pInk = pCutscene->findPaletteColor( pixels[column] );
                    if ( pInk == nullptr )
                        continue;
                    const float32 x = _cutsceneCenter._x + ( static_cast<float32>( column ) - static_cast<float32>( pixels.size() ) * 0.5f ) * _cutscenePixel;
                    const float32 y = _cutsceneCenter._y + ( static_cast<float32>( listRow.size() ) * 0.5f - static_cast<float32>( row ) ) * _cutscenePixel;
                    (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( x, y, -1.0f ) }, float3{ _cutscenePixel }, 0.0f, pInk->_color );
                }
            }
        }

        const ActionGrapplingHook& hook = director.getHook();
        if ( hook.getTarget() != ActionGrapplingHookTarget::None )
        {
            // 사슬은 고리 점 몇 개로 그린다(쥔 탄은 마지막 점이 그 자리다).
            for ( int32 link = 1; link <= kChainLinkCount; ++link )
            {
                const float32 ratio = static_cast<float32>( link ) / static_cast<float32>( kChainLinkCount );
                const float2  point = position + ( hook.getPosition() - position ) * ratio;
                (void)_secretViews.show( manager, _spherePrefab, AbsolutePosition{ float3::fromPlanar( point ) }, float3{ _projectileRadius }, 0.0f, _projectileColor );
            }
        }

        const ActionStageRun& run            = director.getRun();
        const ActionStageDef* pStage         = run.getStage();
        const vector<float2>& listSecretSpot = director.getSecretPositions();
        const float3          secretScale{ _secretRadius * 2.0f };
        for ( size_t secretIndex = 0; pStage != nullptr && secretIndex < listSecretSpot.size(); ++secretIndex )
        {
            if ( run.isSecretFound( pStage->_listSecret[secretIndex] ) )
                continue;
            (void)_secretViews.show( manager, _spherePrefab, AbsolutePosition{ float3::fromPlanar( listSecretSpot[secretIndex] ) }, secretScale, 0.0f, _secretColor );
        }
        if ( pCombat != nullptr )
        {
            for ( const ProjectileState& projectile : pCombat->getProjectiles() )
            {
                (void)_secretViews.show( manager, _spherePrefab, AbsolutePosition{ float3( projectile._position._x, projectile._position._y, 0.0f ) }, float3{ _projectileRadius * 2.0f }, 0.0f,
                                         _projectileColor );
            }
        }
    }
} // namespace sw

#include "ActionPlatformerViewComponent.cpp.gen.inl"
