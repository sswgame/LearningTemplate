#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Client/View/VoiceCapture.h"
#include "Game/Framework/Client/View/VoicePlayback.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Client/ScavengerHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ScavengerGameModeComponent;
    class ScavengerHUDViewModel;
    struct ScavengerCommand;
    class GameObjectManager;

    /**
     * @class ScavengerAvatarComponent
     * @brief 입력 맵 액션을 프레임마다 디렉터 명령으로 넘기고 판을 그리며 HUD 를 채웁니다.
     */
    REFLECT( Category = "CoopScavenger", DisplayName = "Scavenger Avatar",
             Tooltip = "Client side of a coop scavenger expedition: sends commands to the Scavenger Game Mode on the same object, draws the game and fills the HUD" )
    class ScavengerAvatarComponent : public GameModeViewComponent
    {
    private:
        // 표식의 크기(m)입니다.
        static constexpr float3  kAreaSize     = float3( 4.0f, 0.1f, 4.0f );
        static constexpr float3  kDoorSize     = float3( 0.5f, 0.3f, 0.5f );
        static constexpr float3  kScrapSize    = float3( 0.4f, 0.4f, 0.4f );
        static constexpr float3  kCrewSize     = float3( 0.6f, 1.7f, 0.6f );
        static constexpr float3  kThreatSize   = float3( 1.0f, 1.2f, 1.0f );
        static constexpr float32 kCrewSpacing  = 0.9f; ///< 한 곳에 선 승무원 사이
        static constexpr float32 kScrapSpacing = 0.6f; ///< 한 곳에 놓인 고철 사이
        static constexpr int32   kScrapColumns = 4;
        static constexpr float32 kScrapRow     = -1.5f; ///< 고철 줄이 시작하는 깊이
        static constexpr float32 kTerminalAxis = 0.5f;  ///< 걷기 축이 이만큼 기울면 터미널의 물건을 한 칸 옮긴다
        static constexpr uint32  kTerminalUser = 0;     ///< 터미널을 쓰는 로컬 사용자(이 화면의 HUD 가 보이는 승무원)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit ScavengerAvatarComponent( GameObject& owner );
        ~ScavengerAvatarComponent() override;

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
        /** @brief 궤도의 터미널 — 걷기 축의 좌우로 물건을 고르고 쓰기로 고른 물건의 id 를 @p outCommand 에 적습니다. 사용자 0 만 쓴다. */
        void updateTerminal( const ScavengerGameModeComponent& director, float32 axis, bool bBuy, ScavengerCommand& outCommand );
        /** @brief 판을 표식으로 그립니다. */
        void drawGame( GameObjectManager& manager, const ScavengerGameModeComponent& director );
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
        PrefabViewBatch _markers;
        PROPERTY( Transient )
        unique_ptr<ScavengerHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다 — 먼저 지워지면 HUD 가 스스로 뗀다)
        PROPERTY( Transient )
        uint32 _terminalIndex; ///< 터미널에서 고른 진열 칸(화면의 상태라 싣지 않는다)
        PROPERTY( Transient )
        AxisStepEdge _terminalEdge; ///< 눌린 동안 한 칸만 옮긴다
        PROPERTY( Transient )
        VoiceCapture _voiceCapture; ///< 마이크 — 다시 켜면 새로 연다
        PROPERTY( Transient )
        VoicePlayback _voicePlayback;
    };

    ScavengerAvatarComponent::ScavengerAvatarComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&ScavengerAvatarComponent::updateAvatar, &ScavengerAvatarComponent::submitInput>( GameModeInputUser::EachLocal ) )
        , _markers{}
        , _hudViewModel{}
        , _terminalIndex{ 0 }
        , _terminalEdge{}
        , _voiceCapture{}
        , _voicePlayback{}
    {
    }

    ScavengerAvatarComponent::~ScavengerAvatarComponent() = default;

    void ScavengerAvatarComponent::destroyViews( GameObjectManager& manager )
    {
        _markers.destroyAll( manager );
        _voiceCapture.close();
        _voicePlayback.release();
    }

    void ScavengerAvatarComponent::updateAvatar( GameObjectManager& manager, ScavengerGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateVoice( director );
        drawFrame( std::tie( _markers ), manager, &ScavengerAvatarComponent::drawGame, manager, director );
        (void)ensureHUDViewModel( _hudViewModel );
        fillHUD( *_hudViewModel, director );
    }

    void ScavengerAvatarComponent::updateVoice( const ScavengerGameModeComponent& director )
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

    void ScavengerAvatarComponent::updateTerminal( const ScavengerGameModeComponent& director, float32 axis, bool bBuy, ScavengerCommand& outCommand )
    {
        const ShopDef* const pTerminal = director.findTerminal();
        if ( pTerminal == nullptr || pTerminal->_listStock.empty() )
            return;
        const uint32 stockCount = static_cast<uint32>( pTerminal->_listStock.size() );
        const int32  step       = _terminalEdge.consume( axis, kTerminalAxis );
        if ( step != 0 )
            _terminalIndex = ( _terminalIndex + ( step > 0 ? 1u : stockCount - 1u ) ) % stockCount;
        if ( bBuy )
            outCommand._buyItemID = pTerminal->_listStock[_terminalIndex % stockCount]._itemID.key();
    }

    void ScavengerAvatarComponent::submitInput( const GameModeInput& input, ScavengerGameModeComponent& director )
    {
        const uint32 user = input.getLocalUser(); // 로컬 사용자 n 이 승무원 n 을 잡는다(클라이언트는 받은 자리부터)
        // shortcut: 클라이언트의 HUD · 플레이어 색은 승무원 0 을 보인다, 여러 사람 판을 콘텐츠로 열 때 `getLocalCrew` 를 따른다
        const int32      player = director.getLocalCrew() + static_cast<int32>( user );
        ScavengerCommand command;
        command._moveTo          = director.findNeighborToward( player, input.getVector2D( _moveAction ) );
        command._bUseTriggered   = input.wasActionTriggered( _useAction ) ? SW_TRUE : SW_FALSE;
        command._bLeverTriggered = input.wasActionTriggered( _leverAction ) ? SW_TRUE : SW_FALSE;
        if ( input.wasActionTriggered( _doorAction ) )
            command._toggleDoorID = director.findRemoteDoor();
        if ( user == kTerminalUser && director.getExpedition().getPhase() == ScavengerPhase::InOrbit )
            updateTerminal( director, input.getVector2D( _moveAction )._x, command._bUseTriggered == SW_TRUE, command );
        (void)director.submitCrewCommand( player, command ); // 승무원보다 많은 사용자의 입력은 쓸 곳이 없다
    }

    void ScavengerAvatarComponent::drawGame( GameObjectManager& manager, const ScavengerGameModeComponent& director )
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
        const int32 crewCount = expedition.getCrewCount();
        for ( int32 player = 0; player < crewCount; ++player )
        {
            const ScavengerCrewMember& member = *expedition.findCrewMember( player );
            if ( member.isDead() )
                continue;
            const float32 column = static_cast<float32>( player ) - static_cast<float32>( crewCount - 1 ) * 0.5f;
            const float3  offset{ column * kCrewSpacing, kAreaSize._y, 0.0f };
            _markers.showStanding( manager, _markerPrefab, director.computeAreaPosition( member._areaID ) + offset, kCrewSize, player == 0 ? _playerColor : _crewColor );
        }
    }

    void ScavengerAvatarComponent::fillHUD( ScavengerHUDViewModel& outViewModel, const ScavengerGameModeComponent& director ) const
    {
        constexpr int32                  kPlayer = 0; // 이 화면의 HUD 는 승무원 0 을 보인다
        const ScavengerCrewMember* const pPlayer = director.getExpedition().findCrewMember( kPlayer );
        const bool                       bHealth = pPlayer != nullptr && pPlayer->isDead() == false;
        outViewModel.setQuotaLeft( MathUtil::max( 0, director.getQuota() - director.getFulfilled() ) );
        outViewModel.setDaysLeft( director.getDaysLeft() );
        outViewModel.setShipValue( director.getShipValue() );
        outViewModel.setCredits( director.getCredits() );
        outViewModel.setHealthRatio( bHealth ? pPlayer->_healthMachine.getHealthRatio() : 0.0f );
        outViewModel.setDayRatio( director.computeDayRatio() );
        outViewModel.setHour( director.getHour() );
        outViewModel.setScrapPercent( director.computeWeatherPercent( ScavengerExpedition::getScrapValueWeatherName() ) );
        outViewModel.setThreatPercent( director.computeWeatherPercent( ScavengerExpedition::getThreatWeatherName() ) );
        const ShopDef* const pTerminal = director.findTerminal();
        const bool           bStock    = pTerminal != nullptr && pTerminal->_listStock.empty() == false;
        const hashed_string  itemID    = bStock ? pTerminal->_listStock[_terminalIndex % pTerminal->_listStock.size()]._itemID.key() : hashed_string{};
        const ItemDef* const pItem     = director.findItem( itemID );
        outViewModel.setTerminalItem( pItem != nullptr ? string_view( pItem->_name ) : string_view{}, director.computeTerminalPrice( itemID ) );
        outViewModel.setOrbitShown( director.isAcceptingInput() && director.getExpedition().getPhase() == ScavengerPhase::InOrbit );
        outViewModel.setWinShown( director.getMatchResult() == MatchResult::Win );
        outViewModel.setLoseShown( director.getMatchResult() == MatchResult::Lose );
    }
} // namespace sw

#include "ScavengerAvatarComponent.cpp.gen.inl"
