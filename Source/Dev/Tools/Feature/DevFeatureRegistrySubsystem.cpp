#include "pch.h"

#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

namespace sw
{
    DevFeatureRegistrySubsystem::DevFeatureRegistrySubsystem()
        : _mutex{}
        , _registration{ "DevFeatureRegistrySubsystem", RegistrationOrder::Insertion, true, TextCase::IgnoreCase }
        , _listAttached{}
        , _bShutDown{ SW_FALSE }
    {
    }

    DevFeatureRegistrySubsystem::~DevFeatureRegistrySubsystem()
    {
        shutdownSubsystem();
    }

    void DevFeatureRegistrySubsystem::shutdownSubsystem()
    {
        vector<Attached> listAttached;
        {
            ScopedLock<mutex> lock{ _mutex };
            listAttached = std::move( _listAttached );
            _listAttached.clear();
            _bShutDown = SW_TRUE;
        }
        while ( listAttached.empty() == false ) // 붙인 역순으로 푼다
        {
            listAttached.back()._pLease->release();
            listAttached.pop_back();
        }
    }

    bool DevFeatureRegistrySubsystem::registerEntry( const DevFeatureRegistration* pRegistration )
    {
        const auto getName = []( const DevFeatureRegistration& registration )
        { return registration._pName; };
        const auto hasAttach = []( const DevFeatureRegistration& registration )
        { return registration._pAttach != nullptr; };
        if ( validateRegistration( pRegistration, "Dev feature", getName, hasAttach ) == false )
            return false;
        RegistrationResult result = RegistrationResult::Added;
        {
            ScopedLock<mutex> lock{ _mutex };
            result = _registration.add( pRegistration, pRegistration->_pName ); // 잠금은 잎이다 — 거절 로그와 붙이기는 놓은 뒤에 한다
        }
        reportRegistrationRejected( result, "Dev feature", pRegistration->_pName );
        if ( result != RegistrationResult::Added )
            return false;
        reconcile();
        return true;
    }

    void DevFeatureRegistrySubsystem::unregisterEntry( const DevFeatureRegistration* pRegistration )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _registration.remove( pRegistration ) == false )
                return; // 등록되어 있지 않은 기능을 빼는 것은 할 일이 없다
        }
        reconcile(); // 목록이 대체한 옛 줄이 돌아왔으면(새 이미지 취소) 옛 함수로 다시 붙는다
    }

    void DevFeatureRegistrySubsystem::reconcile()
    {
        vector<unique_ptr<DevFeatureLease>>   listReleased;
        vector<const DevFeatureRegistration*> listToAttach;
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( size_t index = _listAttached.size(); index > 0; --index ) // 뒤에 붙은 것부터 — 풀기는 붙인 역순이다
            {
                Attached& attached = _listAttached[index - 1];
                if ( _registration.contains( attached._pRegistration ) )
                    continue;
                listReleased.push_back( std::move( attached._pLease ) );
                VectorUtil::removeAt( _listAttached, index - 1 );
            }
            for ( const DevFeatureRegistration* const pRegistration : _registration.getItems() )
            {
                const bool bTracked = VectorUtil::containsIf( _listAttached, [pRegistration]( const Attached& attached )
                { return attached._pRegistration == pRegistration; } );
                if ( bTracked == false && _bShutDown == SW_FALSE )
                    listToAttach.push_back( pRegistration );
            }
        }

        // 붙이기 · 풀기는 잠금 밖이다 — 기능이 개발 명령 · 관찰자 등록부를 부르고, 그 등록부가 이 등록부를 부를 수도 있다.
        for ( const unique_ptr<DevFeatureLease>& pLease : listReleased )
        {
            pLease->release();
        }
        for ( const DevFeatureRegistration* const pRegistration : listToAttach )
        {
            unique_ptr<DevFeatureLease> pLease     = make_unique<DevFeatureLease>();
            const bool                  bSucceeded = pRegistration->_pAttach( *pLease );
            if ( bSucceeded == false )
            {
                pLease->release();
                SW_LOG_ERROR_ID( "DevFeatureRegistry.AttachFailed", "Dev feature %# could not attach - it stays off until its module reloads", pRegistration->_pName );
            }
            ScopedLock<mutex> lock{ _mutex };
            _listAttached.push_back( Attached{ pRegistration, std::move( pLease ), static_cast<uint8>( bSucceeded ? SW_TRUE : SW_FALSE ) } );
        }
    }

    bool DevFeatureRegistrySubsystem::isAttached( string_view name ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return VectorUtil::containsIf( _listAttached, [name]( const Attached& attached )
        { return attached._bSucceeded == SW_TRUE && StringUtil::equals( attached._pRegistration->_pName, name, TextCase::IgnoreCase ); } );
    }

    size_t DevFeatureRegistrySubsystem::getAttachedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            count = 0;
        for ( const Attached& attached : _listAttached )
        {
            count += attached._bSucceeded == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    size_t DevFeatureRegistrySubsystem::getHeldTokenCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            count = 0;
        for ( const Attached& attached : _listAttached )
        {
            count += attached._pLease->getHeldCount();
        }
        return count;
    }

    /**
     * 기능 DLL 의 등록자(`SW_DEV_FEATURE`)가 붙는 곳이다. 프로세스 범위인 까닭은 게임 기능과 같다 — 엔진 범위는 모듈 내리기보다 먼저 내려가,
     * 기능 DLL 이 내려가며 뗄 때 등록부가 없다.
     */
    SW_MODULE_SUBSYSTEM( Process, Process, DevFeatureRegistrySubsystem, DevFeatureRegistrySubsystem );
} // namespace sw
