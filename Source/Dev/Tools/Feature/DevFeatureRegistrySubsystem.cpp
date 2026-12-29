#include "pch.h"

#include "Dev/Tools/Feature/DevFeatureRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Log/ScopedDeferredLog.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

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
                const DevFeatureRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<DevFeatureRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return false;
                outValue = static_cast<float64>( ( pRegistry->*pGetter )() );
                return true;
            }
        };
    } // namespace

    DevFeatureRegistrySubsystem::DevFeatureRegistrySubsystem()
        : _mutex{}
        , _attachedList{}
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
        if ( RegistrationUtil::validate( pRegistration, "Dev feature", getName, hasAttach ) == false )
            return {};
        Subscription subscription;
        {
            const ScopedDeferredLog deferredLog; // 잠금은 잎이다 — 거절 로그와 붙이기는 놓은 뒤에 한다
            ScopedLock<mutex>       lock{ _mutex };
            subscription = _registration.subscribe( pRegistration, "Dev feature", pRegistration->_pName );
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
        vector<unique_ptr<DevFeatureCleanupList>> releasedList;
        vector<const DevFeatureRegistration*>     toAttachList;
        {
            ScopedLock<mutex> lock{ _mutex };
            const bool        bRunning = _bEngineRunning == SW_TRUE;
            // 뒤에 붙은 것부터 훑어 내보낸다 — 풀기는 붙인 역순이다. 등록 목록은 잠금 아래 이 반복에서 읽는다(람다 본문은 스레드 안전 분석이 잠금을 쥔 것으로 보지 못한다).
            for ( size_t index = _attachedList.size(); index > 0; --index )
            {
                Attached& attached = _attachedList[index - 1];
                if ( bRunning && _registration.contains( attached._pRegistration ) )
                    continue;
                releasedList.push_back( std::move( attached._pCleanupList ) );
                VectorUtil::removeAt( _attachedList, index - 1 );
            }
            for ( const DevFeatureRegistration* const pRegistration : _registration.getItems() )
            {
                const bool bTracked = ContainerUtil::containsIf( _attachedList, [pRegistration]( const Attached& attached )
                { return attached._pRegistration == pRegistration; } );
                if ( bTracked == false && bRunning )
                    toAttachList.push_back( pRegistration );
            }
        }

        // 붙이기 · 풀기는 잠금 밖이다 — 기능이 개발 명령 · 관찰자 등록부를 부르고, 그 등록부가 이 등록부를 부를 수도 있다.
        for ( const unique_ptr<DevFeatureCleanupList>& pCleanupList : releasedList )
        {
            pCleanupList->release();
        }
        for ( const DevFeatureRegistration* const pRegistration : toAttachList )
        {
            unique_ptr<DevFeatureCleanupList> pCleanupList = make_unique<DevFeatureCleanupList>();
            const bool                        bSucceeded   = pRegistration->_pAttach( *pCleanupList );
            if ( bSucceeded == false )
            {
                pCleanupList->release();
                SW_LOG_ERROR_ID( "DevFeatureRegistry.AttachFailed", "Dev feature %# could not attach - it stays off until its module reloads", pRegistration->_pName );
            }
            ScopedLock<mutex> lock{ _mutex };
            _attachTotal += bSucceeded ? 1 : 0;
            _attachedList.push_back( Attached{ pRegistration, std::move( pCleanupList ), static_cast<uint8>( bSucceeded ? SW_TRUE : SW_FALSE ) } );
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
        return ContainerUtil::containsIf( _attachedList, [name]( const Attached& attached )
        { return attached._bSucceeded == SW_TRUE && StringUtil::equals( attached._pRegistration->_pName, name, TextCase::IgnoreCase ); } );
    }

    size_t DevFeatureRegistrySubsystem::getAttachedCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<size_t>( ContainerUtil::countIf( _attachedList, []( const Attached& attached )
        { return attached._bSucceeded == SW_TRUE; } ) );
    }

    size_t DevFeatureRegistrySubsystem::getCleanupCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            count = 0;
        for ( const Attached& attached : _attachedList )
        {
            count += attached._pCleanupList->getCleanupCount();
        }
        return count;
    }

    /**
     * 기능 DLL 의 등록자(`SW_DEV_FEATURE`)가 붙는 곳이다. 프로세스 범위인 까닭은 게임 기능과 같다 — 엔진 범위는 모듈 내리기보다 먼저 내려가,
     * 기능 DLL 이 내려가며 뗄 때 등록부가 없다.
     */
    SW_MODULE_SUBSYSTEM( Process, DevFeatureRegistrySubsystem, DevFeatureRegistrySubsystem );

    // 리로드 시나리오(`dev/engine/automation/engine/dev_feature_reload.scenario.xml`)가 읽는다. 붙인 횟수는 리로드(벽시계 디바운스) 뒤에 오른다.
    SW_AUTOMATION_WATCH( devFeatureAttached, "DevFeature.Attached", "Dev features attached now (a feature whose attach failed is not counted)",
                         &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getAttachedCount>, Simulation );
    SW_AUTOMATION_WATCH( devFeatureHeldTokens, "DevFeature.HeldTokens", "Release tokens the attached dev features hold (0 once they all detached)",
                         &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getCleanupCount>, Simulation );
    SW_AUTOMATION_WALL_WATCH( devFeatureAttachTotal, "DevFeature.AttachTotal", "Successful dev feature attaches since the process started (a module reload adds one per feature)",
                              &DevFeatureRegistrySubsystemInternal::readRegistry<&DevFeatureRegistrySubsystem::getAttachTotal>, nullptr, Simulation );
} // namespace sw
