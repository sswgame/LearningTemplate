#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/VoiceCapture.h"
#include "Game/Framework/Client/View/VoicePlayback.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Client/ScavengerHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScavengerGameModeComponent;
    class ScavengerHUDViewModel;
    struct ScavengerCommand;
    class GameObjectManager;

    /**
     * @class ScavengerViewComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "CoopScavenger", DisplayName = "Scavenger Avatar",
             Tooltip = "Client side of a coop scavenger expedition: sends commands to the Scavenger Game Mode on the same object, draws the game and fills the HUD" )
    class ScavengerViewComponent : public GameModeViewComponent
    {
    private:
        // 표식의 크기(m)입니다.
        static constexpr float3  kAreaSize      = float3( 4.0f, 0.1f, 4.0f );
        static constexpr float3  kDoorSize      = float3( 0.5f, 0.3f, 0.5f );
        static constexpr float3  kScrapSize     = float3( 0.4f, 0.4f, 0.4f );
        static constexpr float3  kCrewSize      = float3( 0.6f, 1.7f, 0.6f );
        static constexpr float3  kThreatSize    = float3( 1.0f, 1.2f, 1.0f );
        static constexpr float32 kCrewSpacing   = 0.9f; ///< 한 곳에 선 승무원 사이
        static constexpr float32 kScrapSpacing  = 0.6f; ///< 한 곳에 놓인 고철 사이
        static constexpr int32   kScrapColumns  = 4;
        static constexpr float32 kScrapRow      = -1.5f; ///< 고철 줄이 시작하는 깊이
        static constexpr float32 kTerminalAxis  = 0.5f;  ///< 걷기 축이 이만큼 기울면 터미널의 물건을 한 칸 옮긴다
        static constexpr uint32  kTerminalUser  = 0;     ///< 터미널을 쓰는 로컬 사용자(화면을 가진 사람)
        static constexpr float32 kWallHeight    = 3.0f;
        static constexpr float32 kWallWidth     = 6.0f; ///< 방 한 칸(`_areaSpacing`)만큼 — 옆 방 벽과 붙는다
        static constexpr float32 kWallThickness = 0.2f;

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit ScavengerViewComponent( GameObject& owner );
        ~ScavengerViewComponent() override;

    protected:
        /** @brief 세운 표식을 지우고 마이크 · 받은 소리를 놓습니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 판을 그리며 HUD 를 채웁니다. */
        void updateAvatar( GameObjectManager& manager, ScavengerGameModeComponent& director );
        /** @brief 들린 말을 재생하고, 원정 중에 말하면 마이크 패킷을 세션에 넘깁니다(듣는 이 · 세기는 세션이 정한다). */
        void updateVoice( const ScavengerGameModeComponent& director );
        /** @brief 입력 맵을 읽어 디렉터 명령으로 넘깁니다. */
        void submitInput( const GameModeInput& input, ScavengerGameModeComponent& director );
        /** @brief 궤도의 터미널 — 걷기 축의 좌우로 물건 · 행선지를 고르고 쓰기로 고른 것의 id 를 @p outCommand 에 적습니다. 사용자 0 만 쓴다. */
        void updateTerminal( const ScavengerGameModeComponent& director, float32 axis, bool bBuy, ScavengerCommand& outCommand );
        /** @brief 터미널에서 물건 다음에 놓인 행선지(회사를 뺀 위성)입니다. 고른 칸이 물건이면 nullptr 입니다. */
        static const ScavengerMoonDef* findTerminalMoon( const ScavengerGameModeComponent& director, uint32 stockCount, uint32 terminalIndex );
        /** @brief 판을 표식으로 그립니다. */
        void drawGame( GameObjectManager& manager, const ScavengerGameModeComponent& director );
        /**
         * @brief 보이는 승무원이 시설 안이면 1인칭(눈 위치 · 보는 방향 · 손전등), 밖이면 도트 화면의 지도 시점으로 렌더 방식을 바꿉니다.
         * @details 장면은 그대로고 프리셋(직교 ↔ 원근)과 도트 후처리 덧칠만 바뀐다. 시설 안으로 · 밖으로 나가는 순간이 전환점이다.
         */
        void updateCamera( GameObjectManager& manager, const ScavengerGameModeComponent& director );
        /** @brief 시설 방(우주선 · 바깥이 아닌 곳)에 살아 있으면 true 입니다. */
        static bool isIndoor( const ScavengerCrewMember* pMember );
        /** @brief HUD 값을 채웁니다. */
        void fillHUD( ScavengerHUDViewModel& outViewModel, const ScavengerGameModeComponent& director ) const;

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that steps to the neighbouring area (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action: pick up, load, sell or unlock (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Lever Action", Tooltip = "InputMap action: land from orbit, take off from the ship (required)" )
        hashed_string _leverAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Door Action", Tooltip = "InputMap action: open or close a security door from the ship (required)" )
        hashed_string _doorAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Light Action", Tooltip = "InputMap action: switch the flashlight (required)" )
        hashed_string _lightAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hit Action", Tooltip = "InputMap action: swing the shovel (required)" )
        hashed_string _hitAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Talk Action", Tooltip = "InputMap action: proximity voice or walkie-talkie line (required)" )
        hashed_string _talkAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "View Action", Tooltip = "InputMap action: cycle the crew member shown (spectate when dead, guide from the ship) (required)" )
        hashed_string _viewAction{};
        PROPERTY( Required, Category = "Camera", DisplayName = "Surface Preset", Tooltip = "Camera preset of the ship and the outside (the pixel-art map view)" )
        hashed_string _surfacePreset{};
        PROPERTY( Required, Category = "Camera", DisplayName = "Facility Preset", Tooltip = "Camera preset inside the facility (first person)" )
        hashed_string _facilityPreset{};
        PROPERTY( Required, Category = "Camera", DisplayName = "Pixel Filter", Tooltip = "Post process material laid over the map view" )
        AssetRef<Material> _dotFilter{};
        PROPERTY( Category = "Camera", DisplayName = "Eye Height", Min = 0.1, Units = m )
        float32 _eyeHeight{ 1.6f };
        PROPERTY( Required, Category = "Look", DisplayName = "Wall Color" )
        SRGBColor _wallColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Marker Prefab", Tooltip = "Prefab with one mesh, spawned for everything the view shows" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "Look", DisplayName = "Ship Color" )
        SRGBColor _shipColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Outside Color" )
        SRGBColor _outsideColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Room Color" )
        SRGBColor _roomColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Open Door Color" )
        SRGBColor _openDoorColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Locked Door Color" )
        SRGBColor _lockedDoorColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Scrap Color" )
        SRGBColor _scrapColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Body Color" )
        SRGBColor _bodyColor{}; ///< 동료 시신
        PROPERTY( Required, Category = "Look", DisplayName = "Threat Color" )
        SRGBColor _threatColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Crew Color" )
        SRGBColor _crewColor{};

        PROPERTY( Transient )
        PrefabViewPool _markers;
        PROPERTY( Transient )
        unique_ptr<ScavengerHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다 — 먼저 지워지면 HUD 가 스스로 뗀다)
        PROPERTY( Transient )
        uint32 _terminalIndex; ///< 터미널에서 고른 칸(진열한 물건, 이어서 행선지 — 화면의 상태라 싣지 않는다)
        PROPERTY( Transient )
        AxisStepEdge _terminalEdge; ///< 눌린 동안 한 칸만 옮긴다
        PROPERTY( Transient )
        AxisStepEdge _turnEdge; ///< 1인칭에서 좌우로 눌린 동안 한 번만 돈다
        PROPERTY( Transient )
        int32 _selectedCrew; ///< 보기 액션으로 고른 승무원(화면의 상태라 싣지 않는다)
        PROPERTY( Transient, ReadOnly, Watch = "Scavenger.ViewCrew", Tooltip = "Index of the crew member on screen" )
        int32 _viewCrew{ 0 }; ///< 이번 프레임에 화면이 보이는 승무원
        PROPERTY( Transient )
        VoiceCapture _voiceCapture; ///< 마이크 — 다시 켜면 새로 연다
        PROPERTY( Transient )
        VoicePlayback _voicePlayback;
    };

    ScavengerViewComponent::ScavengerViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ScavengerViewComponent::updateAvatar, &ScavengerViewComponent::submitInput>( GameModeInputUser::EachLocal ) )
        , _markers{}
        , _hudViewModel{}
        , _terminalIndex{ 0 }
        , _terminalEdge{}
        , _turnEdge{}
        , _selectedCrew{ 0 }
        , _voiceCapture{}
        , _voicePlayback{}
    {
    }

    ScavengerViewComponent::~ScavengerViewComponent() = default;

    void ScavengerViewComponent::destroyViews( GameObjectManager& manager )
    {
        _markers.destroyAll( manager );
        _voiceCapture.close();
        _voicePlayback.release();
    }

    void ScavengerViewComponent::updateAvatar( GameObjectManager& manager, ScavengerGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateVoice( director );
        _viewCrew = director.getExpedition().findViewCrew( director.getLocalCrew(), _selectedCrew );
        updateCamera( manager, director );
        drawFrame( std::tie( _markers ), manager, &ScavengerViewComponent::drawGame, manager, director );
        (void)ensureHUDViewModel( _hudViewModel );
        fillHUD( *_hudViewModel, director );
    }

    void ScavengerViewComponent::updateVoice( const ScavengerGameModeComponent& director )
    {
        ScavengerNetSessionComponent* const pSession = getOwner().getComponent<ScavengerNetSessionComponent>();
        if ( pSession == nullptr )
            return;
        for ( const SeatVoiceBlock& block : pSession->takeHeard() )
        {
            _voicePlayback.push( block );
        }
        _voicePlayback.update();
        vector<vector<uint8>> listPacket;
        _voiceCapture.update( getOwner().getManager(), director.isAcceptingInput(), listPacket );
        for ( const vector<uint8>& packet : listPacket )
        {
            pSession->submitVoice( packet );
        }
    }

    const ScavengerMoonDef* ScavengerViewComponent::findTerminalMoon( const ScavengerGameModeComponent& director, uint32 stockCount, uint32 terminalIndex )
    {
        uint32 index = stockCount;
        for ( const ScavengerMoonDef& moon : director.getMoons() )
        {
            if ( moon._bCompany )
                continue; // 회사는 마감 날의 레버가 잡는다
            if ( index == terminalIndex )
                return &moon;
            ++index;
        }
        return nullptr;
    }

    void ScavengerViewComponent::updateTerminal( const ScavengerGameModeComponent& director, float32 axis, bool bBuy, ScavengerCommand& outCommand )
    {
        const ShopDef* const pTerminal = director.findTerminal();
        if ( pTerminal == nullptr || pTerminal->_listStock.empty() )
            return;
        const uint32 stockCount = static_cast<uint32>( pTerminal->_listStock.size() );
        const uint32 moonCount  = static_cast<uint32>( ContainerUtil::countIf( director.getMoons(), []( const ScavengerMoonDef& moon )
        { return moon._bCompany == false; } ) );
        const uint32 entryCount = stockCount + moonCount;
        const int32  step       = _terminalEdge.consume( axis, kTerminalAxis );
        if ( step != 0 )
            _terminalIndex = ( _terminalIndex + ( step > 0 ? 1u : entryCount - 1u ) ) % entryCount;
        if ( bBuy == false )
            return;
        if ( const ScavengerMoonDef* const pMoon = findTerminalMoon( director, stockCount, _terminalIndex ) )
            outCommand._routeMoonID = pMoon->_id;
        else
            outCommand._buyItemID = pTerminal->_listStock[_terminalIndex]._itemID.key();
    }

    void ScavengerViewComponent::submitInput( const GameModeInput& input, ScavengerGameModeComponent& director )
    {
        const uint32 user   = input.getLocalUser(); // 로컬 사용자 n 이 승무원 n 을 잡는다(클라이언트는 받은 자리부터)
        const int32  player = director.getLocalCrew() + static_cast<int32>( user );
        if ( input.isUserPresent() == false )
        {
            director.releaseCrew( player ); // 빈 명령을 넘기지 않으므로 접속한 사람이 그 자리를 잡았을 때 받아 둔 걸음도 지우지 않는다
            return;
        }
        ScavengerCommand           command;
        const float2               axis    = input.getVector2D( _moveAction );
        const ScavengerExpedition& crew    = director.getExpedition();
        const ScavengerCrewMember* pMember = crew.findCrewMember( player );
        // 1인칭은 화면을 가진 사용자 0 이 자기 눈으로 볼 때만이다 — 앞뒤는 걷고 좌우는 돈다. 그 밖은 지도 방향으로 걷는다.
        const bool bFirstPerson = user == kTerminalUser && _viewCrew == player && isIndoor( pMember );
        // 들어올 때 이미 누르고 있던 좌우가 새 누름으로 읽히지 않게 1인칭 밖에서도 먹는다.
        const int32 turn = user == kTerminalUser ? _turnEdge.consume( axis._x, kTerminalAxis ) : 0;
        if ( bFirstPerson )
        {
            const float2 facing = pMember->_facing;
            if ( axis._y > kTerminalAxis )
            {
                command._moveTo = director.findNeighborToward( player, facing );
            }
            else if ( axis._y < -kTerminalAxis )
            {
                command._moveTo = director.findNeighborToward( player, float2{ -facing._x, -facing._y } );
                command._face   = facing; // 마주 본 채 물러난다(Coil-Head)
            }
            if ( turn != 0 )
                command._face = crew.getFacility().computeTurnedFacing( pMember->_areaID, facing, turn );
        }
        else
        {
            command._moveTo = director.findNeighborToward( player, axis );
        }
        command._bLightTriggered = input.wasActionTriggered( _lightAction ) ? SW_TRUE : SW_FALSE;
        command._bHitTriggered   = input.wasActionTriggered( _hitAction ) ? SW_TRUE : SW_FALSE;
        command._bTalkTriggered  = input.wasActionTriggered( _talkAction ) ? SW_TRUE : SW_FALSE;
        if ( user == kTerminalUser && input.wasActionTriggered( _viewAction ) )
            _selectedCrew = crew.findNextLivingCrew( _selectedCrew );
        command._bUseTriggered   = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        command._bLeverTriggered = input.wasActionTriggered( _leverAction ) ? SW_TRUE : SW_FALSE;
        if ( input.wasActionTriggered( _doorAction ) )
            command._toggleDoorID = director.findRemoteDoor();
        if ( user == kTerminalUser && director.getExpedition().getPhase() == ScavengerPhase::InOrbit )
            updateTerminal( director, axis._x, command._bUseTriggered == SW_TRUE, command );
        (void)director.submitCrewCommand( player, command ); // 승무원보다 많은 사용자의 입력은 쓸 곳이 없다
    }

    void ScavengerViewComponent::drawGame( GameObjectManager& manager, const ScavengerGameModeComponent& director )
    {
        const ScavengerExpedition& expedition = director.getExpedition();
        const ScavengerFacility&   facility   = expedition.getFacility();
        const hashed_string&       ship       = ScavengerFacility::getShipAreaID();
        const hashed_string&       outside    = ScavengerFacility::getOutsideAreaID();
        if ( expedition.getPhase() == ScavengerPhase::Landed )
        {
            for ( const AreaDef& area : facility.getGraph().getAreas() )
            {
                const SRGBColor& color = area._id == ship ? _shipColor : ( area._id == outside ? _outsideColor : _roomColor );
                _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( area._id ), kAreaSize, color );
            }
            for ( const AreaLink& link : facility.getGraph().getLinks() )
            {
                const float3 middle = ( director.computeAreaPosition( link._from )._value + director.computeAreaPosition( link._to )._value ) * 0.5f;
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition{ middle }, kDoorSize,
                                       facility.canTraverse( link._from, link._to ) ? _openDoorColor : _lockedDoorColor );
            }
            int32 scrapIndex = 0;
            for ( const ScavengerScrap& scrap : facility.getGroundScrap() )
            {
                const float32 column = static_cast<float32>( scrapIndex % kScrapColumns );
                const float3  offset{ ( column - static_cast<float32>( kScrapColumns - 1 ) * 0.5f ) * kScrapSpacing, kAreaSize._y, kScrapRow };
                _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( scrap._areaID ) + offset, kScrapSize, scrap.isBody() ? _bodyColor : _scrapColor );
                ++scrapIndex;
            }
            for ( const ScavengerThreat& threat : director.getThreats() )
            {
                _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( threat._areaID ), kThreatSize, _threatColor );
            }
        }
        else
        {
            _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( ship ), kAreaSize, _shipColor );
        }
        const ScavengerCrewMember* const pViewCrew    = expedition.findCrewMember( _viewCrew );
        const bool                       bFirstPerson = expedition.getPhase() == ScavengerPhase::Landed && isIndoor( pViewCrew );
        if ( bFirstPerson )
        {
            // 1인칭 방의 벽 — 이어진 곳이 없는 쪽에만 세운다(문 표식이 이어진 쪽을 보인다).
            const float3  center     = director.computeAreaPosition( pViewCrew->_areaID )._value;
            const float32 half       = kWallWidth * 0.5f;
            const float2  arrSide[4] = {
                float2{ 0.0f,  1.0f},
                float2{ 1.0f,  0.0f},
                float2{ 0.0f, -1.0f},
                float2{-1.0f,  0.0f}
            };
            for ( const float2& side : arrSide )
            {
                if ( director.findNeighborToward( _viewCrew, side ).empty() == false )
                    continue;
                const float3 size{ side._x != 0.0f ? kWallThickness : kWallWidth, kWallHeight, side._y != 0.0f ? kWallThickness : kWallWidth };
                _markers.showStanding( manager, _markerPrefab, AbsolutePosition{
                                                                   center + float3{ side._x * half, 0.0f, side._y * half }
                },
                                       size, _wallColor );
            }
        }
        const int32 crewCount = expedition.getCrewCount();
        for ( int32 player = 0; player < crewCount; ++player )
        {
            const ScavengerCrewMember& member   = *expedition.findCrewMember( player );
            const bool                 bOwnEyes = bFirstPerson && player == _viewCrew;
            if ( member.isDead() || bOwnEyes )
                continue;
            const float32 column = static_cast<float32>( player ) - static_cast<float32>( crewCount - 1 ) * 0.5f;
            const float3  offset{ column * kCrewSpacing, kAreaSize._y, 0.0f };
            _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( member._areaID ) + offset, kCrewSize, player == 0 ? _playerColor : _crewColor );
        }
    }

    bool ScavengerViewComponent::isIndoor( const ScavengerCrewMember* pMember )
    {
        if ( pMember == nullptr || pMember->isDead() )
            return false;
        return pMember->_areaID != ScavengerFacility::getShipAreaID() && pMember->_areaID != ScavengerFacility::getOutsideAreaID();
    }

    void ScavengerViewComponent::updateCamera( GameObjectManager& manager, const ScavengerGameModeComponent& director )
    {
        CameraDirectorComponent* const   pRig    = CameraDirectorComponent::findViewDirector( manager );
        const ScavengerCrewMember* const pMember = director.getExpedition().findCrewMember( _viewCrew );
        if ( pRig == nullptr || pMember == nullptr )
            return;
        const bool           bFirstPerson = director.getExpedition().getPhase() == ScavengerPhase::Landed && isIndoor( pMember );
        const hashed_string& preset       = bFirstPerson ? _facilityPreset : _surfacePreset;
        if ( pRig->getActivePresetID() != preset && pRig->activatePreset( preset ) == false )
            SW_LOG_ERROR_ID( "Scavenger.UnknownCameraPreset", "Scavenger avatar: the camera catalog has no preset '%#'", preset.c_str() );
        // 눈 오브젝트(디렉터의 대상)가 보이는 승무원의 자리 · 보는 방향을 따른다. 지도 시점은 같은 자리를 위에서 본다.
        const float3 eye = director.computeAreaPosition( pMember->_areaID )._value + float3{ 0.0f, bFirstPerson ? _eyeHeight : 0.0f, 0.0f };
        placeRoot( manager, pRig->getTarget(), AbsolutePosition{ eye }, float3{ 1.0f, 1.0f, 1.0f } );
        if ( GameObject* const pEye = manager.resolveGameObject( pRig->getTarget() ) )
        {
            if ( SceneComponent* const pRoot = pEye->getPrimarySceneComponent() )
                pRoot->setLocalRotation( float3{ 0.0f, OrientationUtil::computeYaw( float3{ pMember->_facing._x, 0.0f, pMember->_facing._y } ), 0.0f } );
            if ( PointLightComponent* const pLight = pEye->getComponent<PointLightComponent>() )
                pLight->setActive( pMember->_bLightOn == SW_TRUE );
        }
        // 도트 화면은 지도 시점에만 덧칠한다. 프리셋에 후처리 설정이 없어 덧칠이 다른 값을 덮지 않는다.
        PostProcessSettings  filter;
        PostProcessBlendable entry;
        entry._materialPath = _dotFilter;
        entry._location     = PostProcessBlendableLocation::BeforeTonemap;
        filter._listBlendable.push_back( entry );
        pRig->setPostProcessOverlay( getHandle(), filter, bFirstPerson ? 0.0f : 1.0f );
    }

    void ScavengerViewComponent::fillHUD( ScavengerHUDViewModel& outViewModel, const ScavengerGameModeComponent& director ) const
    {
        const ScavengerCrewMember* const pPlayer = director.getExpedition().findCrewMember( _viewCrew ); // HUD 는 화면이 보이는 승무원이다
        const bool                       bHealth = pPlayer != nullptr && pPlayer->isDead() == false;
        outViewModel.setQuotaLeft( MathUtil::max( 0, director.getQuota() - director.getFulfilled() ) );
        outViewModel.setDaysLeft( director.getDaysLeft() );
        outViewModel.setShipValue( director.getShipValue() );
        outViewModel.setCredits( director.getCredits() );
        outViewModel.setHealthRatio( bHealth ? pPlayer->_healthStateMachine.getHealthRatio() : 0.0f );
        outViewModel.setDayRatio( director.computeDayRatio() );
        outViewModel.setHour( director.getHour() );
        outViewModel.setScrapPercent( director.computeWeatherPercent( ScavengerExpedition::getScrapValueWeatherName() ) );
        outViewModel.setThreatPercent( director.computeWeatherPercent( ScavengerExpedition::getThreatWeatherName() ) );
        const ShopDef* const pTerminal = director.findTerminal();
        const uint32         stock     = pTerminal != nullptr ? static_cast<uint32>( pTerminal->_listStock.size() ) : 0;
        const hashed_string  itemID    = _terminalIndex < stock ? pTerminal->_listStock[_terminalIndex]._itemID.key() : hashed_string{};
        const ItemDef* const pItem     = director.findItem( itemID );
        if ( const ScavengerMoonDef* const pMoon = findTerminalMoon( director, stock, _terminalIndex ) )
            outViewModel.setTerminalItem( string_view( pMoon->_name ), director.computeRouteCost( *pMoon ) );
        else
            outViewModel.setTerminalItem( pItem != nullptr ? string_view( pItem->_name ) : string_view{}, director.computeTerminalPrice( itemID ) );
        outViewModel.setOrbitShown( director.isAcceptingInput() && director.getExpedition().getPhase() == ScavengerPhase::InOrbit );
        outViewModel.setWinShown( director.getMatchResult() == MatchResult::Win );
        outViewModel.setLoseShown( director.getMatchResult() == MatchResult::Lose );
        const ScavengerCrewMember* const pOwn    = director.getExpedition().findCrewMember( static_cast<int32>( kTerminalUser ) );
        const bool                       bOther  = pOwn != nullptr && _viewCrew != static_cast<int32>( kTerminalUser );
        const bool                       bLanded = director.getExpedition().getPhase() == ScavengerPhase::Landed; // 궤도에서도 보기 액션은 승무원을 고른다
        outViewModel.setOtherView( bOther && bLanded && pOwn->isDead(), bOther && bLanded && pOwn->isDead() == false, _viewCrew + 1 );
        outViewModel.setLightShown( bLanded && bHealth && pPlayer->_bLightOn == SW_TRUE );
        outViewModel.setWarning( director.getExpedition().computeWarningSteps( _viewCrew ) );
    }
} // namespace sw

#include "ScavengerViewComponent.cpp.gen.inl"
