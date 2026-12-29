#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ForensicComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<ForensicComponent> s_forensicComponentStateRegistration{ "ForensicComponent" };
    } // namespace

    bool ForensicTest::reveal( int32 x, int32 y, vector<int32>& inoutListRevealed ) const
    {
        const bool bInside = 0 <= x && x < _width && 0 <= y && y < _height;
        if ( bInside == false )
            return false;
        for ( const int32 cell : _listTarget )
        {
            const int32 dx    = cell % _width - x;
            const int32 dy    = cell / _width - y;
            const bool  bNear = -_radius <= dx && dx <= _radius && -_radius <= dy && dy <= _radius;
            if ( bNear && VectorUtil::contains( inoutListRevealed, cell ) == false )
                inoutListRevealed.push_back( cell );
        }
        return true;
    }

    bool ForensicTest::isShown( const vector<int32>& listRevealed ) const
    {
        if ( _listTarget.empty() )
            return false;
        return static_cast<float32>( listRevealed.size() ) >= _requiredShare * static_cast<float32>( _listTarget.size() );
    }

    ForensicComponent::ForensicComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void ForensicComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    bool ForensicComponent::begin( string_view testID )
    {
        const hashed_string id( testID );
        const bool          bKnown = VectorUtil::findBy<&ForensicTest::_id>( _listTest, id ) != nullptr;
        if ( bKnown == false || _solved.hasClue( id ) )
            return false;
        _activeTest = id;
        restart();
        return true;
    }

    bool ForensicComponent::apply( int32 x, int32 y )
    {
        const ForensicTest* pTest = findActive();
        if ( pTest == nullptr || pTest->reveal( x, y, _listRevealed ) == false )
            return false;
        ++_uses;
        const bool bShown = pTest->isShown( _listRevealed );
        if ( bShown && pTest->_listCandidate.empty() )
            return solve( *pTest );
        const bool bOutOfTries = pTest->_tries > 0 && _uses >= pTest->_tries;
        if ( bShown == false && bOutOfTries )
            restart(); // 분석 기회를 다 썼다
        return true;
    }

    bool ForensicComponent::match( string_view candidateID )
    {
        const ForensicTest* pTest  = findActive();
        const bool          bShown = pTest != nullptr && pTest->isShown( _listRevealed );
        if ( bShown == false || pTest->_answer != hashed_string( candidateID ) )
            return false;
        return solve( *pTest );
    }

    const ForensicTest* ForensicComponent::findActive() const
    {
        return _activeTest.empty() ? nullptr : VectorUtil::findBy<&ForensicTest::_id>( _listTest, _activeTest );
    }

    bool ForensicComponent::solve( const ForensicTest& test )
    {
        DialogueRunnerComponent* pRunner = getOwner().getComponent<DialogueRunnerComponent>();
        if ( pRunner == nullptr || pRunner->grantRecordItem( test._evidence, test._revision ) == false )
            return false;
        (void)_solved.addClue( test._id );
        _activeTest = hashed_string{};
        restart();
        return true;
    }

    void ForensicComponent::restart()
    {
        _listRevealed.clear();
        _uses = 0;
    }
} // namespace sw
