#include "pch.h"

#include "Engine/Server/ServiceHealthRegistry.h"

namespace sw
{
    const utf8* toString( HealthState state )
    {
        switch ( state )
        {
            case HealthState::Ok:
                return "ok";
            case HealthState::Degraded:
                return "degraded";
            case HealthState::Failing:
                return "failing";
        }
        return "unknown";
    }

    ServiceHealthRegistry::ServiceHealthRegistry( const Duration livenessTimeout )
        : _listCheck{}
        , _mutex{}
        , _lastTick{}
        , _livenessTimeout{ livenessTimeout }
        , _bTicked{ SW_FALSE }
        , _bDraining{ SW_FALSE }
    {
    }

    int32 ServiceHealthRegistry::registerCheck( string_view name, bool bRequiredForReady )
    {
        ScopedLock<mutex> lock{ _mutex };
        // 같은 이름은 같은 검사다. 서비스를 멈췄다 다시 시작해도(모듈 리로드) 보고에 같은 줄이 둘 생기지 않는다.
        for ( size_t validateIndex = 0; validateIndex < _listCheck.size(); ++validateIndex )
        {
            Check& existing = _listCheck[validateIndex];
            if ( existing._name != name )
                continue;
            existing._state = HealthState::Failing;
            existing._detail.clear();
            existing._bRequiredForReady = bRequiredForReady ? SW_TRUE : SW_FALSE;
            return static_cast<int32>( validateIndex );
        }
        Check& check             = _listCheck.emplace_back();
        check._name              = string( name );
        check._bRequiredForReady = bRequiredForReady ? SW_TRUE : SW_FALSE;
        return static_cast<int32>( _listCheck.size() ) - 1;
    }

    void ServiceHealthRegistry::setCheck( int32 validateIndex, HealthState state, string_view detail )
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( validateIndex < 0 || validateIndex >= static_cast<int32>( _listCheck.size() ) )
            return;
        Check& check  = _listCheck[static_cast<size_t>( validateIndex )];
        check._state  = state;
        check._detail = string( detail );
    }

    void ServiceHealthRegistry::markTick( MonotonicNanoseconds now )
    {
        ScopedLock<mutex> lock{ _mutex };
        _lastTick = now;
        _bTicked  = SW_TRUE;
    }

    void ServiceHealthRegistry::setDraining( bool bDraining )
    {
        ScopedLock<mutex> lock{ _mutex };
        _bDraining = bDraining ? SW_TRUE : SW_FALSE;
    }

    void ServiceHealthRegistry::setLivenessTimeout( Duration timeout )
    {
        ScopedLock<mutex> lock{ _mutex };
        _livenessTimeout = timeout;
    }

    bool ServiceHealthRegistry::isLive( MonotonicNanoseconds now ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return isLiveLocked( now );
    }

    bool ServiceHealthRegistry::isReady( MonotonicNanoseconds now ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return isReadyLocked( now );
    }

    bool ServiceHealthRegistry::isDraining() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _bDraining == SW_TRUE;
    }

    void ServiceHealthRegistry::writeReport( string& outText, MonotonicNanoseconds now ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        outText += isLiveLocked( now ) ? "live 1\n" : "live 0\n";
        outText += isReadyLocked( now ) ? "ready 1\n" : "ready 0\n";
        outText += _bDraining == SW_TRUE ? "draining 1\n" : "draining 0\n";
        for ( const Check& check : _listCheck )
        {
            outText += "check ";
            outText += check._name;
            outText.push_back( ' ' );
            outText += toString( check._state );
            if ( check._detail.empty() == false )
            {
                outText.push_back( ' ' );
                outText += check._detail;
            }
            outText.push_back( '\n' );
        }
    }

    bool ServiceHealthRegistry::isLiveLocked( MonotonicNanoseconds now ) const
    {
        return _bTicked == SW_TRUE && now - _lastTick <= _livenessTimeout;
    }

    bool ServiceHealthRegistry::isReadyLocked( MonotonicNanoseconds now ) const
    {
        if ( isLiveLocked( now ) == false || _bDraining == SW_TRUE )
            return false;
        for ( const Check& check : _listCheck )
        {
            if ( check._bRequiredForReady == SW_TRUE && check._state == HealthState::Failing )
                return false;
        }
        return true;
    }
} // namespace sw
