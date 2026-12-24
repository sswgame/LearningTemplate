#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/InvestigationComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<InvestigationComponent> s_investigationComponentStateRegistration{ "InvestigationComponent" };
    } // namespace

    InvestigationComponent::InvestigationComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void InvestigationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _location.empty() && _listLocation.empty() == false )
            _location = _listLocation.front()._id;
        showLocation();
    }

    void InvestigationComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        if ( io.isWriting() == false && io.isOk() )
            showLocation();
    }

    bool InvestigationComponent::move( string_view locationID )
    {
        const hashed_string id( locationID );
        const bool          bKnown = VectorUtil::findBy<&InvestigationLocation::_id>( _listLocation, id ) != nullptr;
        if ( bKnown == false || findIdleRunner() == nullptr )
            return false;
        _location = id;
        showLocation();
        return true;
    }

    bool InvestigationComponent::examine( string_view spotID )
    {
        const InvestigationSpot* pSpot   = findOpenSpot( hashed_string( spotID ) );
        DialogueRunnerComponent* pRunner = findIdleRunner();
        const bool               bReady  = pSpot != nullptr && pRunner != nullptr;
        if ( bReady == false || pRunner->startDialogue( pSpot->_node ) == false )
            return false;
        (void)_examined.addClue( pSpot->_id );
        return true;
    }

    bool InvestigationComponent::show( string_view spotID, string_view evidenceID )
    {
        const InvestigationSpot* pSpot   = findOpenSpot( hashed_string( spotID ) );
        DialogueRunnerComponent* pRunner = findIdleRunner();
        const hashed_string      clueID( evidenceID );
        const bool               bReady = pSpot != nullptr && pRunner != nullptr;
        if ( bReady == false || pRunner->getRecord().getEvidence().hasClue( clueID ) == false )
            return false;
        const InvestigationReaction* pOther = nullptr;
        for ( const InvestigationReaction& reaction : _listReaction )
        {
            if ( reaction._spot != pSpot->_id )
                continue;
            if ( reaction._evidence == clueID )
                return pRunner->startDialogue( reaction._node );
            if ( reaction._evidence.empty() )
                pOther = &reaction;
        }
        if ( pOther != nullptr )
            (void)pRunner->startDialogue( pOther->_node );
        return false;
    }

    bool InvestigationComponent::connect( string_view firstID, string_view secondID )
    {
        DialogueRunnerComponent* pRunner = findIdleRunner();
        if ( pRunner == nullptr )
            return false;
        const hashed_string first( firstID );
        const hashed_string second( secondID );
        const ClueBoard&    evidence = pRunner->getRecord().getEvidence();
        if ( evidence.hasClue( first ) == false || evidence.hasClue( second ) == false )
            return false;
        for ( const InvestigationLogic& logic : _listLogic )
        {
            if ( ClueLink{ logic._first, logic._second }.isSame( first, second ) )
                return pRunner->startDialogue( logic._node );
        }
        return false;
    }

    uint32 InvestigationComponent::countRemaining() const
    {
        vector<const InvestigationSpot*> listSpot;
        collectOpenSpots( listSpot );
        uint32 count = 0;
        for ( const InvestigationSpot* pSpot : listSpot )
        {
            if ( _examined.hasClue( pSpot->_id ) == false )
                ++count;
        }
        return count;
    }

    void InvestigationComponent::collectOpenSpots( vector<const InvestigationSpot*>& outListSpot ) const
    {
        outListSpot.clear();
        const DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return;
        for ( const InvestigationSpot& spot : _listSpot )
        {
            const bool bUnlocked = spot._requires.empty() || pRunner->getRecord().getEvidence().hasClue( spot._requires );
            if ( spot._location == _location && bUnlocked )
                outListSpot.push_back( &spot );
        }
    }

    DialogueRunnerComponent* InvestigationComponent::findIdleRunner() const
    {
        DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr )
            return nullptr;
        const DialogueRunnerState state = pRunner->getState();
        const bool                bBusy = state == DialogueRunnerState::ShowingDialogue || state == DialogueRunnerState::WaitingForChoice;
        return bBusy ? nullptr : pRunner;
    }

    const InvestigationSpot* InvestigationComponent::findOpenSpot( const hashed_string& spotID ) const
    {
        vector<const InvestigationSpot*> listSpot;
        collectOpenSpots( listSpot );
        for ( const InvestigationSpot* pSpot : listSpot )
        {
            if ( pSpot->_id == spotID )
                return pSpot;
        }
        return nullptr;
    }

    void InvestigationComponent::showLocation()
    {
        GameObjectManager* const pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        for ( const InvestigationLocation& location : _listLocation )
        {
            GameObject* const pObject = location._object.isValid() ? pManager->resolveGameObject( location._object ) : nullptr;
            if ( pObject != nullptr )
                pObject->setActive( location._id == _location );
        }
    }
} // namespace sw
