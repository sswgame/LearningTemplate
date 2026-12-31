#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/Client/AreaMapDesc.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class MetroidvaniaGameModeComponent;
    class MetroidvaniaHUDViewModel;

    /**
     * @class MetroidvaniaHUDViewModel
     * @brief 메트로배니아 HUD 의 뷰모델입니다. `MetroidvaniaViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Metroidvania HUD View Model" )
    class MetroidvaniaHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f }; ///< 체력 · 스태미나 비율(0..1)과 남은 물약입니다
        PROPERTY( DisplayName = "Stamina Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _staminaRatio{ 1.0f };
        PROPERTY( DisplayName = "Flasks" )
        int32 _flaskCount{ 0 };
        PROPERTY( DisplayName = "Currency" )
        int32 _currency{ 0 };
        PROPERTY( DisplayName = "Completion Percent" )
        int32 _completion{ 0 }; ///< 보이는 완료율은 내린 정수다
        PROPERTY( DisplayName = "Tool Ammo" )
        int32 _toolAmmo{ 0 };
        PROPERTY( DisplayName = "Crest" )
        string _crest{};
        PROPERTY( DisplayName = "Selected Charm" )
        string _charm{};
        PROPERTY( DisplayName = "Compass Room" )
        string _compassRoom{}; ///< 나침반이 보이는 방 이름(빈 글이면 아무것도 보이지 않는다)
        PROPERTY( DisplayName = "Thought" )
        string _thought{};
        PROPERTY( DisplayName = "Dead Visibility" )
        WidgetVisibility _deadVisibility{ WidgetVisibility::Collapsed }; ///< 죽음 글을 보이거나 숨깁니다(죽어 되살아나기를 기다리는 동안)
        PROPERTY( DisplayName = "Deaths Left Visibility" )
        WidgetVisibility _deathsLeftVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Deaths Left" )
        int32 _deathsLeft{ 0 }; ///< 판을 지기까지 남은 죽음 수(상한이 없는 판이면 `_deathsLeftVisibility` 가 칸을 숨긴다)
    };

    /** @brief 지역 하나에 있을 때만 도는 날씨 입자입니다. */
    REFLECT()
    struct MetroidvaniaAreaEffect
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Area id of the area graph" )
        hashed_string _area{};
        PROPERTY( Required, Tooltip = "Object with the VFX component of the weather" )
        GameObjectHandle _body{};
    };

    /**
     * @class MetroidvaniaViewComponent
     * @brief `Move` 축과 액션을 디렉터에 넘기고 몸 · 적 · 줍는 것 · 시체 · HUD 를 맞춥니다.
     */
    REFLECT( Category = "Metroidvania", DisplayName = "Metroidvania View",
             Tooltip = "Client side of a metroidvania game: sends input commands to the Metroidvania Game Mode on the same object and shows the player, enemies, pickups, the corpse and the HUD" )
    class MetroidvaniaViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit MetroidvaniaViewComponent( GameObject& owner );
        ~MetroidvaniaViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 모습 · HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, MetroidvaniaGameModeComponent& director );
        void submitInput( const GameModeInput& input, MetroidvaniaGameModeComponent& director );
        /** @brief 지도 액션이 지도 화면을 열고, 떠 있으면 닫습니다. */
        void updateMap( const GameModeInput& input, const MetroidvaniaGameModeComponent& director );
        /** @brief 지금 지도에 그려진 방으로 지도 화면을 엽니다. */
        void openMap( const MetroidvaniaGameModeComponent& director );
        void destroyViews( GameObjectManager& manager ) override;
        void updateScene( GameObjectManager& manager, const MetroidvaniaGameModeComponent& director ) const;
        /** @brief 새 먹물 · 적의 예고 · 처치를 터뜨리고 지금 지역의 날씨만 돌립니다. */
        void updateEffects( GameObjectManager& manager, const MetroidvaniaGameModeComponent& director );
        /**
         * @brief @p burst 의 횟수가 @p shownCount 보다 늘었으면 그 자리에서 효과를 다시 틉니다. 새로 튼 효과가 있으면 true 입니다.
         * @details shortcut: 한 프레임에 여럿이 나면 마지막 자리 하나만 튼다. 겹친 적이 한꺼번에 예고하는 판이 생기면 효과 오브젝트를 목록으로 둔다.
         */
        static bool playBurst( GameObjectManager& manager, GameObjectHandle body, const MetroidvaniaBurst& burst, int32& shownCount );
        /** @brief 오브젝트의 VFX 컴포넌트입니다. 없으면 nullptr 입니다. */
        static VFXComponent* findEffect( GameObjectManager& manager, GameObjectHandle body );
        /** @brief 오브젝트 하나를 보이거나 숨기고, 보이면 평면 자리 @p position 을 가운데로 @p size 로 둡니다. */
        static void placeBody( GameObjectManager& manager, GameObjectHandle body, bool bShown, const float2& position, const float3& size );
        void        updateHUD( const MetroidvaniaGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that runs and climbs (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action of the jump, higher while held (required)" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dash Action", Tooltip = "InputMap action of the dash (required)" )
        hashed_string _dashAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action", Tooltip = "InputMap action of the attack (required)" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Heavy Attack Action", Tooltip = "InputMap action that charges a heavy attack while held and swings it when released (required)" )
        hashed_string _heavyAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Guard Action", Tooltip = "InputMap action that parries when pressed and guards while held (required)" )
        hashed_string _guardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action that uses a site (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Flask Action", Tooltip = "InputMap action that drinks a flask (required)" )
        hashed_string _flaskAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Charm Action", Tooltip = "InputMap action that wears or takes off the charms beside a rest site (required)" )
        hashed_string _charmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Focus Action", Tooltip = "InputMap action held on the ground to heal with soul (required)" )
        hashed_string _focusAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Tool Action", Tooltip = "InputMap action that throws the tool of the crest (required)" )
        hashed_string _toolAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Crest Action", Tooltip = "InputMap action that changes the crest beside a rest site (required)" )
        hashed_string _crestAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Listen Action", Tooltip = "InputMap action that reads the thought of a nearby enemy (required)" )
        hashed_string _listenAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Next Charm Action", Tooltip = "InputMap action that selects the next charm at a rest site (required)" )
        hashed_string _charmNextAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Map Action", Tooltip = "InputMap action that opens the map screen (required)" )
        hashed_string _mapAction{};
        PROPERTY( Required, Category = "UI", DisplayName = "Map Document", Tooltip = "UI document of the map screen (required)" )
        AssetRef<UIDocumentAsset> _mapDocument{};
        PROPERTY( Category = "Scene", DisplayName = "Player Body", Tooltip = "Object shown as the player" )
        GameObjectHandle _playerBody{};
        PROPERTY( Category = "Scene", DisplayName = "Corpse Body", Tooltip = "Object shown where the dropped currency lies" )
        GameObjectHandle _corpseBody{};
        PROPERTY( Category = "Scene", DisplayName = "Enemy Bodies", Tooltip = "Objects shown as the enemies, in enemy order" )
        vector<GameObjectHandle> _listEnemyBody{};
        PROPERTY( Category = "Scene", DisplayName = "Pickup Bodies", Tooltip = "Objects shown as the pickups, in pickup order" )
        vector<GameObjectHandle> _listPickupBody{};
        PROPERTY( Category = "Scene", DisplayName = "Rush Body", Tooltip = "Object shown as the boss-rush opponent" )
        GameObjectHandle _rushBody{};
        PROPERTY( Category = "Scene", DisplayName = "Tool Bodies", Tooltip = "Objects shown as thrown tools in flight (at least as many as a tool carries)" )
        vector<GameObjectHandle> _listToolBody{};
        PROPERTY( Category = "Scene", DisplayName = "Ink Effect", Tooltip = "Object with the VFX component of the ink burst" )
        GameObjectHandle _inkBody{};
        PROPERTY( Category = "Scene", DisplayName = "Enemy Cue Effect", Tooltip = "Object with the VFX component that flashes on an enemy when it starts winding up an attack" )
        GameObjectHandle _enemyCueBody{};
        PROPERTY( Category = "Scene", DisplayName = "Execution Effect", Tooltip = "Object with the VFX component of the finishing blow on a posture-broken enemy" )
        GameObjectHandle _executionBody{};
        PROPERTY( Category = "Scene", DisplayName = "Area Effects", Tooltip = "Weather effect per area; only the one of the current area plays" )
        vector<MetroidvaniaAreaEffect> _listAreaEffect{};
        PROPERTY( Category = "Look", DisplayName = "Tool Size", Units = m, Meta = "Shape=None" )
        float3 _toolSize{ 0.3f, 0.15f, 0.15f };
        PROPERTY( NoSave )
        int32 _shownInk{ 0 };
        PROPERTY( NoSave )
        int32 _shownEnemyCue{ 0 };
        PROPERTY( NoSave )
        int32 _shownExecution{ 0 };
        PROPERTY( Watch = "Metroidvania.EnemyCueEffects", Tooltip = "Enemy cue effects played", NoSave, ReadOnly )
        int32 _playedEnemyCues{ 0 };
        PROPERTY( Watch = "Metroidvania.ExecutionEffects", Tooltip = "Finishing blow effects played", NoSave, ReadOnly )
        int32 _playedExecutions{ 0 };
        PROPERTY( Watch = "Metroidvania.AreaEffects", Tooltip = "Area effects playing now", NoSave, ReadOnly )
        int32 _playingAreaEffects{ 0 };
        PROPERTY( Category = "Look", DisplayName = "Enemy Size", Units = m, Meta = "Shape=None" )
        float3 _enemySize{ 0.9f, 1.0f, 0.9f };
        PROPERTY( Category = "Look", DisplayName = "Startup Scale", Tooltip = "Enemy height multiplier while it winds up an attack (the parry cue)", Min = 0.1 )
        float32 _startupScale{ 1.4f };
        PROPERTY( Category = "Look", DisplayName = "Marker Size", Tooltip = "Size of pickups and of the corpse", Units = m, Meta = "Shape=None" )
        float3 _markerSize{ 0.5f, 0.5f, 0.5f };

        PROPERTY( NoSave )
        UIOwnedScreen _mapScreen; ///< 연 지도 화면. 판을 나가면 함께 닫힌다
    };

    MetroidvaniaViewComponent::MetroidvaniaViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&MetroidvaniaViewComponent::updateView, &MetroidvaniaViewComponent::submitInput>() )
        , _mapScreen{}
    {
    }

    MetroidvaniaViewComponent::~MetroidvaniaViewComponent() = default;

    void MetroidvaniaViewComponent::updateView( GameObjectManager& manager, MetroidvaniaGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateScene( manager, director );
        updateEffects( manager, director );
        updateHUD( director );
    }

    void MetroidvaniaViewComponent::submitInput( const GameModeInput& input, MetroidvaniaGameModeComponent& director )
    {
        updateMap( input, director );
        MetroidvaniaPlayerCommand command;
        command._move       = input.getVector2D( _moveAction );
        command._bJumpHeld  = input.isActionDown( _jumpAction ) ? SW_TRUE : SW_FALSE;
        command._bHeavyHeld = input.isActionDown( _heavyAction ) ? SW_TRUE : SW_FALSE;
        command._bGuardHeld = input.isActionDown( _guardAction ) ? SW_TRUE : SW_FALSE;
        command._bFocusHeld = input.isActionDown( _focusAction ) ? SW_TRUE : SW_FALSE;
        // 누름마다 액션과 비트 한 줄이다. 점프 · 패리는 누른 순간(`wasActionPressed`), 나머지는 액션의 트리거를 따른다.
        struct PressSource
        {
            const hashed_string* _pAction;
            MetroidvaniaPress    _press;
        };
        if ( input.wasActionPressed( _jumpAction ) )
            command.press( MetroidvaniaPress::Jump );
        if ( input.wasActionPressed( _guardAction ) )
            command.press( MetroidvaniaPress::Parry );
        const PressSource arrTriggered[] = {
            {     &_dashAction,      MetroidvaniaPress::Dash},
            {   &_attackAction,    MetroidvaniaPress::Attack},
            {      &_useAction,       MetroidvaniaPress::Use},
            {    &_flaskAction,     MetroidvaniaPress::Flask},
            {    &_charmAction,     MetroidvaniaPress::Charm},
            {&_charmNextAction, MetroidvaniaPress::CharmNext},
            {     &_toolAction,      MetroidvaniaPress::Tool},
            {    &_crestAction,     MetroidvaniaPress::Crest},
            {   &_listenAction,    MetroidvaniaPress::Listen},
        };
        for ( const PressSource& source : arrTriggered )
        {
            if ( input.wasActionTriggered( *source._pAction ) )
                command.press( source._press );
        }
        // 이겼으면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        (void)director.submitPlayerInput( command );
    }

    void MetroidvaniaViewComponent::updateMap( const GameModeInput& input, const MetroidvaniaGameModeComponent& director )
    {
        const bool bOpenPressed = input.wasActionTriggered( _mapAction ); // 떠 있어도 읽는다 — 읽는 차례가 의도의 칸이라 기록과 재생이 같아야 한다
        if ( _mapScreen.find() == nullptr )
        {
            if ( bOpenPressed )
                openMap( director );
            return;
        }
        // 지도는 모달이라 게임 입력(`input`)이 막힌다. 닫는 누름은 화면 조작이므로 막지 않은 입력 맵에서 읽는다.
        const InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        if ( pInput != nullptr && pInput->getInputMap().wasActionTriggered( _mapAction ) )
            _mapScreen.reset();
    }

    void MetroidvaniaViewComponent::openMap( const MetroidvaniaGameModeComponent& director )
    {
        UISubsystem* const pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        if ( pUI == nullptr )
            return;
        AreaMapDesc desc;
        for ( const AreaDef& area : director.getAreaGraph().getAreas() )
        {
            if ( director.getMapState().isShownOnMap( area._id ) )
                desc._listRoom.push_back( AreaMapRoom::make( director.getAreaGraph(), area, director.getArea() ) );
        }
        _mapScreen = UIOwnedScreen( *pUI, desc.open( *pUI, _mapDocument.path() ) );
    }

    void MetroidvaniaViewComponent::destroyViews( GameObjectManager& /*manager*/ )
    {
        _mapScreen.reset();
    }

    void MetroidvaniaViewComponent::placeBody( GameObjectManager& manager, GameObjectHandle body, bool bShown, const float2& position, const float3& size )
    {
        if ( bShown )
            (void)GameModeViewComponent::placeBody( manager, body, MetroidvaniaGameModeComponent::toAbsolute( position ), size );
        else
            hideBody( manager, body );
    }

    void MetroidvaniaViewComponent::updateScene( GameObjectManager& manager, const MetroidvaniaGameModeComponent& director ) const
    {
        const float2 halfExtents = director.getMotor().getSettings()._halfExtents;
        const bool   bAlive      = director.getPhase() != MetroidvaniaPhase::Dead;
        placeBody( manager, _playerBody, bAlive, director.getMotor().getPosition(), float3( halfExtents._x * 2.0f, halfExtents._y * 2.0f, halfExtents._x * 2.0f ) );
        const DeathDrop& corpse = director.getRespawnState().getCorpse();
        placeBody( manager, _corpseBody, corpse._bActive == SW_TRUE, corpse._position, _markerSize );
        const vector<MetroidvaniaGameModeComponent::Enemy>& listEnemy  = director.getEnemies();
        bool                                                bRushShown = false;
        for ( size_t index = 0; index < listEnemy.size(); ++index )
        {
            const bool             bRush       = listEnemy[index]._bRush == SW_TRUE;
            const GameObjectHandle body        = bRush ? _rushBody : ( index < _listEnemyBody.size() ? _listEnemyBody[index] : GameObjectHandle{} );
            const float32          heightScale = listEnemy[index]._startup.isActive() ? _startupScale : 1.0f;
            placeBody( manager, body, director.isEnemyAlive( index ), listEnemy[index]._position, float3( _enemySize._x, _enemySize._y * heightScale, _enemySize._z ) );
            bRushShown = bRushShown || bRush;
        }
        if ( bRushShown == false )
            hideBody( manager, _rushBody );
        const vector<ProjectileState>& listTool = director.getTools();
        for ( size_t index = 0; index < _listToolBody.size(); ++index )
        {
            const bool   bShown   = index < listTool.size();
            const float2 position = bShown ? float2{ listTool[index]._position._x, listTool[index]._position._y } : float2{};
            placeBody( manager, _listToolBody[index], bShown, position, _toolSize );
        }
        const vector<MetroidvaniaPickupPlacement>& listPickup = director.getPickupPlacements();
        for ( size_t index = 0; index < _listPickupBody.size() && index < listPickup.size(); ++index )
        {
            placeBody( manager, _listPickupBody[index], director.isPickupLeft( index ), listPickup[index]._position, _markerSize );
        }
    }

    VFXComponent* MetroidvaniaViewComponent::findEffect( GameObjectManager& manager, GameObjectHandle body )
    {
        GameObject* const pObject = body.isValid() ? manager.resolveGameObject( body ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<VFXComponent>() : nullptr;
    }

    bool MetroidvaniaViewComponent::playBurst( GameObjectManager& manager, GameObjectHandle body, const MetroidvaniaBurst& burst, int32& shownCount )
    {
        const bool bNew = burst._count > shownCount;
        shownCount      = burst._count;
        return bNew && playEffect( manager, body, MetroidvaniaGameModeComponent::toAbsolute( burst._position ) );
    }

    void MetroidvaniaViewComponent::updateEffects( GameObjectManager& manager, const MetroidvaniaGameModeComponent& director )
    {
        (void)playBurst( manager, _inkBody, director.getInk(), _shownInk );
        _playedEnemyCues += playBurst( manager, _enemyCueBody, director.getEnemyCue(), _shownEnemyCue ) ? 1 : 0;
        _playedExecutions += playBurst( manager, _executionBody, director.getExecution(), _shownExecution ) ? 1 : 0;
        _playingAreaEffects = 0;
        for ( const MetroidvaniaAreaEffect& areaEffect : _listAreaEffect )
        {
            VFXComponent* const pEffect = findEffect( manager, areaEffect._body );
            if ( pEffect == nullptr )
                continue;
            const bool bHere = areaEffect._area == director.getArea();
            if ( bHere && pEffect->isPlaying() == false )
                pEffect->play();
            else if ( bHere == false && pEffect->isPlaying() )
                pEffect->stop();
            _playingAreaEffects += pEffect->isPlaying() ? 1 : 0;
        }
    }

    void MetroidvaniaViewComponent::updateHUD( const MetroidvaniaGameModeComponent& director )
    {
        MetroidvaniaHUDViewModel& hud    = ensureHUDViewModel<MetroidvaniaHUDViewModel>();
        const HealthStateMachine& health = director.getPlayer().getHealthStateMachine();
        hud.setRatio( hud._healthRatio, health.getHealthRatio() );
        hud.setRatio( hud._staminaRatio, director.getPlayer().getStamina().getRatio() );
        hud.set( hud._flaskCount, director.getRespawnState().getFlaskCharges() );
        hud.set( hud._currency, director.getCurrency() );
        hud.set( hud._completion, static_cast<int32>( director.getMapState().computeCompletionPercent() ) );
        hud.setShown( hud._deadVisibility, director.getPhase() == MetroidvaniaPhase::Dead && director.isMatchEnded() == false );
        const optional<int32> deathsLeft = director.findDeathsLeft();
        hud.set( hud._deathsLeft, deathsLeft.value_or( 0 ) );
        hud.setShown( hud._deathsLeftVisibility, deathsLeft.has_value() );
        const MetroidvaniaCrestDef* pCrest = director.findCurrentCrest();
        hud.set( hud._crest, pCrest != nullptr ? string_view( pCrest->_id.c_str() ) : string_view{} );
        hud.set( hud._toolAmmo, director.getToolAmmo() );
        hud.set( hud._charm, string_view( director.findCursorCharm().c_str() ) );
        hud.set( hud._compassRoom, string_view( director.findCompassRoom().c_str() ) );
        hud.set( hud._thought, director.getThought() );
    }
} // namespace sw

#include "MetroidvaniaViewComponent.cpp.gen.inl"
