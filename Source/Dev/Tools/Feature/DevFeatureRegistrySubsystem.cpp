#include "pch.h"

#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

namespace sw
{
    namespace
    {
        struct DevFeatureRegistrySubsystemInternal
        {
            /** @brief 감시 값 `DevFeature.*` 하나를 등록부의 조회 @p pGetter 로 읽습니다. 엔진 밖이면 값이 없다. */
            template <auto pGetter>
            [[nodiscard]] static bool readRegistry( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const DevFeatureRegistrySubsystem* const pRegistry = engine::findSubsystem<DevFeatureRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pRegistry->*pGetter )() );
                return true;
            }
        };
    } // namespace

    DevFeatureRegistrySubsystem::DevFeatureRegistrySubsystem()
        : _mutex{}
        , _listAttached{}
        , _attachTotal{ 0 }
        , _bEngineRunning{ SW_FALSE }
        , _registration{ "DevFeatureRegistrySubsystem", RegistrationOrder::Insertion, TextCase::IgnoreCase,
                         SW_DELEGATE_METHOD( RegistrationList<const DevFeatureRegistration>::ReleaseFunction, &DevFeatureRegistrySubsystem::releaseEntry, this ) }
    {
    }

    DevFeatureRegistrySubsystem::~DevFeatureRegistrySubsystem()
    {
        shutdownSubsystem();
    }

    void DevFeatureRegistrySubsystem::setEngineRunning( bool bRunning )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _bEngineRunning = bRunning ? SW_TRUE : SW_FALSE;
        }
        reconcile();
    }

    Subscription DevFeatureRegistrySubsystem::subscribeEntry( const DevFeatureRegistration* pRegistration )
    {
        const auto getName = []( const DevFeatureRegistration& registration )
        { return registration._pName; };
        const auto hasAttach = []( const DevFeatureRegistration& registration )
        { return registration._pAttach != nullptr; };
        if ( validateRegistration( pRegistration, "Dev feature", getName, hasAttach ) == false )
            return {};
        Subscription subscription;
        {
            const ScopedDeferredLog deferredLog; // 잠금은 잎이다 — 거절 로그와 붙이기는 놓은 뒤에 한다
            ScopedLock<mutex>       lock{ _mutex };
            subscription = _registration.addSubscribed( pRegistration, "Dev feature", pRegistration->_pName );
        }
        if ( subscription.isActive() )
            reconcile();
        return subscription;
    }

    void DevFeatureRegistrySubsystem::releaseEntry( const DevFeatureRegistration* pRegistration )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            if ( _registration.remove( pRegistration ) == false )
                return; // 이미 빠진 기능이면 할 일이 없다
        }
        reconcile(); // 목록이 대체한 옛 줄이 돌아왔으면(새 이미지 취소) 옛 함수로 다시 붙는다
    }

    void DevFeatureRegistrySubsystem::reconcile()
    {
        vector<unique_ptr<DevFeatureLease>>   listReleased;
        vector<const DevFeatureRegistration*> listToAttach;
        {
            ScopedLock<mutex> lock{ _mutex };
            const bool        bRunning = _bEngineRunning == SW_TRUE;
            // 등록 목록은 잠금 아래 이 반복에서 읽고 표시만 한다 — 람다 본문은 스레드 안전 분석이 잠금을 쥔 것으로 보지 못한다(참조로 묶어도 같다).
            vector<uint8> listGoneMark( _listAttached.size(), 0 );
            for ( size_t index = 0; index < _listAttached.size(); ++index )
            {
                const bool bGone    = bRunning == false || _registration.contains( _listAttached[index]._pRegistration ) == false;
                listGoneMark[index] = bGone ? 1 : 0;
            }
            size_t           markIndex = 0;
            vector<Attached> listGone  = VectorUtil::extractIf( _listAttached, [&listGoneMark, &markIndex]( const Attached& )
             { return listGoneMark[markIndex++] != 0; } );             // 앞에서부터 원소마다 한 번씩 불린다
            for ( size_t index = listGone.size(); index > 0; --index ) // 뒤에 붙은 것부터 — 풀기는 붙인 역순이다
            {
                listReleased.push_back( std::move( listGone[index - 1]._pLease ) );
            }
            for ( const DevFeatureRegistration* const pRegistration : _registration.getItems() )
            {
                const bool bTracked = VectorUtil::containsIf( _listAttached, [pRegistration]( const Attached& attached )
                { return attached._pRegistration == pRegistration; } );
                if ( bTracked == false && bRunning )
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
            _attachTotal += bSucceeded ? 1 : 0;
            _listAttached.push_back( Attached{ pRegistration, std::move( pLease ), static_cast<uint8>( bSucceeded ? SW_TRUE : SW_FALSE ) } );
        }
    }

    uint64 DevFeatureRegistrySubsystem::getAttachTotal() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _attachTotal;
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
    SW_MODULE_SUBSYSTEM( Process, DevFeatureRegistrySubsystem, DevFeatureRegistrySubsystem );

    // 리로드 시나리오(`engine/automation/devfeaturereload.scenario.xml`)가 읽는다. 붙인 횟수는 리로드(벽시계 디바운스) 뒤에 오른다.
    SW_AUTOMATION_WATCH( devFeatureAttached, "DevFeature.Attached", "Dev features attached now (a feature whose attach failed is not counted)",
                         &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getAttachedCount>, Simulation );
    SW_AUTOMATION_WATCH( devFeatureHeldTokens, "DevFeature.HeldTokens", "Release tokens the attached dev features hold (0 once they all detached)",
                         &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getHeldTokenCount>, Simulation );
    SW_AUTOMATION_WALL_WATCH( devFeatureAttachTotal, "DevFeature.AttachTotal", "Successful dev feature attaches since the process started (a module reload adds one per feature)",
                              &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getAttachTotal>, nullptr, Simulation );
} // namespace sw
