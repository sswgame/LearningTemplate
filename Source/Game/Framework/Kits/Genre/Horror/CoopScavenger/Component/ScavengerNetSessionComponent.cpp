#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    namespace
    {
        struct ScavengerNetSessionComponentInternal
        {
            /** @brief 클라이언트가 보내는 누름입니다. 걸음은 입력의 `_buttonMask`(곳 번호 + 1, 0 은 서 있기), 돌아볼 쪽은 입력의 `_move`(0 벡터면 걸은 쪽)다. */
            ENUM()
            enum class Action : uint32
            {
                Use,
                Lever,
                Door, ///< 인자: 곳 번호
                Buy,  ///< 인자: 터미널 진열 칸
                Light,
                Hit,
                Talk,
                Route, ///< 인자: 카탈로그의 위성 번호
            };

            static constexpr int32 kNoIndex = -1;

            /** @brief 곳 @p areaID 의 번호입니다. 없으면 `kNoIndex` 입니다. */
            static int32 findAreaIndex( const ScavengerGameModeComponent& director, const hashed_string& areaID )
            {
                const vector<AreaDef>& listArea = director.getExpedition().getFacility().getGraph().getAreas();
                for ( size_t index = 0; index < listArea.size(); ++index )
                {
                    if ( listArea[index]._id == areaID )
                        return static_cast<int32>( index );
                }
                return kNoIndex;
            }

            static hashed_string findAreaID( const ScavengerGameModeComponent& director, int32 index )
            {
                const vector<AreaDef>& listArea = director.getExpedition().getFacility().getGraph().getAreas();
                return VectorUtil::isValidIndex( listArea, index ) ? listArea[static_cast<size_t>( index )]._id : hashed_string{};
            }

            static int32 findStockIndex( const ScavengerGameModeComponent& director, const hashed_string& itemID )
            {
                const ShopDef* const pTerminal  = director.findTerminal();
                const size_t         stockCount = pTerminal != nullptr ? pTerminal->_listStock.size() : 0;
                for ( size_t index = 0; index < stockCount; ++index )
                {
                    if ( pTerminal->_listStock[index]._itemID.key() == itemID )
                        return static_cast<int32>( index );
                }
                return kNoIndex;
            }

            static int32 findMoonIndex( const ScavengerGameModeComponent& director, const hashed_string& moonID )
            {
                const vector<ScavengerMoonDef>& listMoon = director.getMoons();
                for ( size_t index = 0; index < listMoon.size(); ++index )
                {
                    if ( listMoon[index]._id == moonID )
                        return static_cast<int32>( index );
                }
                return kNoIndex;
            }

            static hashed_string findMoonID( const ScavengerGameModeComponent& director, int32 index )
            {
                const ScavengerMoonDef* const pMoon = VectorUtil::findAt( director.getMoons(), index );
                return pMoon != nullptr ? pMoon->_id : hashed_string{};
            }

            static hashed_string findStockItemID( const ScavengerGameModeComponent& director, int32 index )
            {
                const ShopDef* const pTerminal = director.findTerminal();
                return pTerminal != nullptr && VectorUtil::isValidIndex( pTerminal->_listStock, index ) ? pTerminal->_listStock[static_cast<size_t>( index )]._itemID.key() : hashed_string{};
            }
        };
    } // namespace

    ScavengerNetSessionComponent::ScavengerNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
    }

    ScavengerNetSessionComponent::~ScavengerNetSessionComponent() = default;

    float32 ScavengerNetSessionComponent::computeTalkGain( bool bSpeakerDead, bool bListenerDead, bool bRadio, int32 areaSteps, float32 neighborGain )
    {
        if ( bSpeakerDead )
            return bListenerDead ? 1.0f : 0.0f;
        const bool bAnyDistance = bListenerDead || bRadio;
        if ( bAnyDistance || areaSteps == 0 )
            return 1.0f;
        return areaSteps == 1 ? neighborGain : 0.0f;
    }

    ScavengerGameModeComponent* ScavengerNetSessionComponent::findDirector() const
    {
        // 원정을 열기 전의 디렉터는 없는 것으로 본다(자리 · 상태 · 음성이 모두 원정을 읽는다)
        ScavengerGameModeComponent* pDirector = getOwner().getComponent<ScavengerGameModeComponent>();
        return pDirector != nullptr && pDirector->findPhase().has_value() ? pDirector : nullptr;
    }

    int32 ScavengerNetSessionComponent::getSeatCount() const
    {
        const ScavengerGameModeComponent* pDirector = findDirector();
        return pDirector != nullptr ? pDirector->getExpedition().getCrewCount() : 0;
    }

    void ScavengerNetSessionComponent::updateServerGame( GameObjectManager& /*manager*/, SeatSessionServer& server )
    {
        using Internal                        = ScavengerNetSessionComponentInternal;
        ScavengerGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return;
        const uint32 mask = server.getRemoteMask();
        pDirector->setRemoteSeats( mask );
        for ( const SeatAction& action : server.takeActions() )
        {
            ScavengerCommand command;
            if ( action._action == static_cast<uint32>( Internal::Action::Use ) )
                command._bUseTriggered = SW_TRUE;
            else if ( action._action == static_cast<uint32>( Internal::Action::Lever ) )
                command._bLeverTriggered = SW_TRUE;
            else if ( action._action == static_cast<uint32>( Internal::Action::Door ) )
                command._toggleDoorID = Internal::findAreaID( *pDirector, action._argument );
            else if ( action._action == static_cast<uint32>( Internal::Action::Buy ) )
                command._buyItemID = Internal::findStockItemID( *pDirector, action._argument );
            else if ( action._action == static_cast<uint32>( Internal::Action::Light ) )
                command._bLightTriggered = SW_TRUE;
            else if ( action._action == static_cast<uint32>( Internal::Action::Hit ) )
                command._bHitTriggered = SW_TRUE;
            else if ( action._action == static_cast<uint32>( Internal::Action::Talk ) )
                command._bTalkTriggered = SW_TRUE;
            else if ( action._action == static_cast<uint32>( Internal::Action::Route ) )
                command._routeMoonID = Internal::findMoonID( *pDirector, action._argument );
            else
                continue; // 모르는 명령은 버린다
            // 그 때에 할 수 없는 명령은 규칙이 거절한다 — 클라이언트의 판이 늦은 것이라 알리지 않는다
            (void)pDirector->submitCrewCommand( action._seat, command );
        }
        for ( int32 seat = kHostSeat + 1; seat < getSeatCount(); ++seat )
        {
            const SeatInput* pInput = server.findInput( seat );
            if ( pInput == nullptr || ( mask & ( 1u << seat ) ) == 0 )
                continue;
            ScavengerCommand command; // 걸음과 돌아볼 쪽만 — 앞에서 넣은 누름은 남는다
            command._face   = pInput->_move;
            command._moveTo = Internal::findAreaID( *pDirector, static_cast<int32>( pInput->_buttonMask - 1u ) );
            (void)pDirector->submitCrewCommand( seat, command ); // 판이 끝났으면 거절한다
        }
    }

    void ScavengerNetSessionComponent::writeSeatState( GameObjectManager& /*manager*/, int32 /*seat*/, vector<uint8>& outBytes )
    {
        // 협동이라 자리마다 가릴 것이 없다
        const ScavengerGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return;
        Archive archive;
        pDirector->writeState( archive );
        outBytes = archive.releaseBytes();
    }

    void ScavengerNetSessionComponent::updateClientGame( GameObjectManager& /*manager*/, SeatSessionClient& client )
    {
        using Internal                        = ScavengerNetSessionComponentInternal;
        ScavengerGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return;
        // 받은 상태가 받아 둔 명령을 덮으므로 내 명령을 먼저 꺼낸다
        const ScavengerCommand command = pDirector->takeCrewCommand( pDirector->getLocalCrew() );
        // 돌기는 한 프레임의 누름이고 입력은 비신뢰라, 서버의 상태가 그쪽을 볼 때까지 되풀이해 보낸다. 새로 걸으면 걸은 쪽을 본다.
        const bool bFaces = command._face._x != 0.0f || command._face._y != 0.0f;
        if ( bFaces || command._moveTo.empty() == false )
            _pendingFace = command._face;
        SeatInput input;
        input._move       = _pendingFace;
        input._buttonMask = static_cast<uint32>( Internal::findAreaIndex( *pDirector, command._moveTo ) + 1 );
        client.sendInput( input );
        if ( command._bUseTriggered == SW_TRUE )
            client.sendAction( static_cast<uint32>( Internal::Action::Use ), 0 );
        if ( command._bLeverTriggered == SW_TRUE )
            client.sendAction( static_cast<uint32>( Internal::Action::Lever ), 0 );
        if ( command._bLightTriggered == SW_TRUE )
            client.sendAction( static_cast<uint32>( Internal::Action::Light ), 0 );
        if ( command._bHitTriggered == SW_TRUE )
            client.sendAction( static_cast<uint32>( Internal::Action::Hit ), 0 );
        if ( command._bTalkTriggered == SW_TRUE )
            client.sendAction( static_cast<uint32>( Internal::Action::Talk ), 0 );
        if ( command._toggleDoorID.empty() == false )
            client.sendAction( static_cast<uint32>( Internal::Action::Door ), Internal::findAreaIndex( *pDirector, command._toggleDoorID ) );
        if ( command._buyItemID.empty() == false )
            client.sendAction( static_cast<uint32>( Internal::Action::Buy ), Internal::findStockIndex( *pDirector, command._buyItemID ) );
        if ( command._routeMoonID.empty() == false )
            client.sendAction( static_cast<uint32>( Internal::Action::Route ), Internal::findMoonIndex( *pDirector, command._routeMoonID ) );
        vector<uint8> bytes;
        if ( client.takeState( bytes ) == false || bytes.empty() )
            return;
        Archive archive( bytes.data(), bytes.size() );
        if ( pDirector->readState( archive ) == false )
        {
            SW_LOG_WARNING_ID( "Scavenger.BadNetState", "[Scavenger] 서버의 상태 %# 바이트를 읽지 못해 버립니다", bytes.size() );
            return;
        }
        // 상태에는 서버가 아직 쓰지 않은 내 누름이 들어 있다 — 버리지 않으면 다음 프레임에 다시 보낸다
        (void)pDirector->takeCrewCommand( pDirector->getLocalCrew() );
        const ScavengerExpedition::CrewMember* const pMember = pDirector->getExpedition().findCrewMember( pDirector->getLocalCrew() );
        if ( pMember != nullptr && float2::getDistance( pMember->_facing, _pendingFace ) <= MathUtil::kLooseEpsilon )
            _pendingFace = float2{};
    }

    float32 ScavengerNetSessionComponent::computeVoiceGain( int32 speaker, int32 listener ) const
    {
        const ScavengerGameModeComponent* pDirector = findDirector();
        if ( pDirector == nullptr )
            return 0.0f;
        const ScavengerExpedition::CrewMember* const pSpeaker  = pDirector->getExpedition().findCrewMember( speaker );
        const ScavengerExpedition::CrewMember* const pListener = pDirector->getExpedition().findCrewMember( listener );
        if ( pSpeaker == nullptr || pListener == nullptr )
            return 0.0f;
        return computeTalkGain( pSpeaker->isDead(), pListener->isDead(), pDirector->hasRadio(), pDirector->computeCrewSteps( speaker, listener ), _neighborVoiceGain );
    }
} // namespace sw

#include "ScavengerNetSessionComponent.cpp.gen.inl"
