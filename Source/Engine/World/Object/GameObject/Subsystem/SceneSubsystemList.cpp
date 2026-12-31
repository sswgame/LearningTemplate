#include "pch.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemList.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Diagnostics/Profiling/ProfileStatGroup.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    SceneSubsystemList::SceneSubsystemList( const ISubsystemLocator* pEngineScope )
        : _scope{ pEngineScope }
        , _listEntry{}
    {
    }

    void SceneSubsystemList::create( GameObjectManager& manager )
    {
        // 기능 서비스는 기능 폴더가 정적 초기화에서 올린 줄로 만든다 — 코어는 그 타입을 모른다(`ISceneSubsystem.h`). 씬 범위가 소유하고 의존 순서로 세운다.
        const vector<const SceneSubsystemRegistration*>& listRegistration = SceneSubsystemRegistry::getAll();
        vector<Entry>                                    listCreated;
        listCreated.reserve( listRegistration.size() );
        for ( const SceneSubsystemRegistration* pRegistration : listRegistration )
        {
            ISceneSubsystem& service = pRegistration->_pCreate( manager, _scope );
            // 구간은 서비스 이름으로 여기서 한 번 받는다 — 서비스마다 손으로 구간을 걸지 않아도 새 서비스가 계측에서 빠지지 않는다.
            const utf8* pName = service.getSubsystemName();
            // 프레임 일이 없는 서비스는 `completeFrameJob` 구간을 받지 않는다(불리지 않는다 — 구간 슬롯을 아낀다).
            const ProfileScopeID updateScopeID   = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.service.", pName, &ProfileStatGroup::kSceneService );
            const ProfileScopeID completeScopeID = pRegistration->hasFrameJob() ? FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.serviceJob.", pName, nullptr ) : ProfileScopeID{};
            listCreated.push_back( Entry{ pRegistration, &service, updateScopeID, completeScopeID } );
        }
        // 한 단계 안에서는 프레임 일을 넘기는 서비스가 먼저 돈다 — 일이 같은 단계의 뒤 서비스와 겹친다. 의존은 "일 없는 쪽 → 일 있는 쪽" 뿐이라 접근 선언이 무엇이든 순환이 생기지 않는다
        // (일을 넘기는 서비스가 같은 단계의 일 없는 서비스에 기대면 순환 오류다). 뒤 서비스가 일의 데이터를 고치면 `validateJobs` 가 알린다.
        for ( const Entry& job : listCreated )
        {
            if ( job._pRegistration->hasFrameJob() == false )
                continue;
            for ( const Entry& plain : listCreated )
            {
                if ( plain._pRegistration->hasFrameJob() == false && plain._pRegistration->_frameStep == job._pRegistration->_frameStep )
                    _scope.addDependency( *plain._pService, *job._pService );
            }
        }
        if ( _scope.initializeAll( SubsystemHostMask::All ) == false )
            SW_LOG_ERROR_ID( "GameObjectManager.SceneSubsystemsFailedStart", "Scene subsystems failed to start: %#", _scope.getError().c_str() );
        // 갱신도 초기화 순서다 — 같은 단계의 서비스가 서로 기대면 의존으로 적는다.
        _listEntry.reserve( listCreated.size() );
        for ( const uint32 index : _scope.getInitializeOrder() )
        {
            const Subsystem& subsystem = _scope.getSubsystem( index );
            for ( const Entry& entry : listCreated )
            {
                if ( entry._pService == &subsystem )
                    _listEntry.push_back( entry );
            }
        }
        validateJobs();
    }

    void SceneSubsystemList::validateJobs() const
    {
        for ( size_t serviceIndex = 0; serviceIndex < _listEntry.size(); ++serviceIndex )
        {
            const SceneSubsystemRegistration& registration = *_listEntry[serviceIndex]._pRegistration;
            if ( registration.hasFrameJob() == false )
                continue;
            const utf8* pName = _listEntry[serviceIndex]._pService->getSubsystemName();
            if ( _listEntry[serviceIndex]._pService->findFrameJob() == nullptr )
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobMissing", "Scene service '%#' is registered with a frame job but findFrameJob() returns none - the manager cannot wait for it", pName );
            // 마치는 단계가 넘기는 단계 뒤가 아니면 일은 다음 프레임의 그 단계 앞에서 마친다. 그 사이 씬이 통째로 바뀌므로 일은 씬 데이터를 읽지 않아야 한다(제 사본만).
            const SceneFrameStep completeStep = *registration._completeStep;
            if ( completeStep <= registration._frameStep )
            {
                const SceneFrameAccess& jobAccess     = registration._jobAccess;
                const bool              bReadsNothing = jobAccess._reads.isEmpty() && jobAccess._readsPrevious.isEmpty();
                const bool              bNoAccess     = jobAccess._writes.isEmpty() && bReadsNothing;
                if ( bNoAccess == false )
                {
                    SW_LOG_ERROR_ID( "GameObjectManager.NextFrameJobAccess", "Scene service '%#' completes its frame job at step %# of the next frame but declares scene data access - a job that spans frames may only read its own copy",
                                     pName, EnumNameCache::getEnumName( completeStep ) );
                }
                continue;
            }
            for ( size_t otherIndex = serviceIndex + 1; otherIndex < _listEntry.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other = *_listEntry[otherIndex]._pRegistration;
                // 두 일의 사이(넘긴 단계 끝 ~ 마치는 단계 앞)가 겹치면 같이 돈다 — 겹치는 접근이면 워커끼리 경합한다.
                const bool bWindowsOverlap = other.hasFrameJob() && other._frameStep < completeStep && registration._frameStep < *other._completeStep;
                if ( bWindowsOverlap == false || registration._jobAccess.hasConflictWith( other._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.FrameJobAccessConflict", "Scene services '%#' and '%#' run frame jobs at the same time with conflicting scene data access - move one completion step or split the data",
                                 pName, _listEntry[otherIndex]._pService->getSubsystemName() );
            }
            // 일이 도는 사이(넘긴 단계의 뒤 서비스 ~ 마치는 단계 앞)에 다른 서비스의 갱신이 겹치는 데이터를 고치거나 일이 쓰는 데이터를 읽으면 경합이다 — 갱신의 접근 선언을 읽는 자리.
            for ( size_t otherIndex = 0; otherIndex < _listEntry.size(); ++otherIndex )
            {
                const SceneSubsystemRegistration& other         = *_listEntry[otherIndex]._pRegistration;
                const bool                        bAfterLaunch  = other._frameStep == registration._frameStep && otherIndex > serviceIndex;
                const bool                        bInsideWindow = registration._frameStep < other._frameStep && other._frameStep < completeStep;
                const bool                        bDuringJob    = otherIndex != serviceIndex && ( bAfterLaunch || bInsideWindow );
                if ( bDuringJob == false || other._updateAccess.hasConflictWith( registration._jobAccess ) == false )
                    continue;
                SW_LOG_ERROR_ID( "GameObjectManager.ServiceUpdateDuringFrameJob", "Scene service '%#' updates at step %# while the frame job of '%#' runs with conflicting scene data access - move the update or the job's completion step",
                                 _listEntry[otherIndex]._pService->getSubsystemName(), EnumNameCache::getEnumName( other._frameStep ), pName );
            }
        }
    }

    void SceneSubsystemList::waitJobs()
    {
        for ( Entry& entry : _listEntry )
        {
            if ( FrameJob* const pJob = entry._pService->findFrameJob() )
                pJob->wait();
        }
    }

    void SceneSubsystemList::completeJobs( SceneFrameStep step )
    {
        // 이 단계에서 마치는 일을 모두 기다린 뒤 결과를 쓴다 — 한 서비스의 쓰기(씬)가 아직 도는 다른 일의 읽기와 겹치지 않는다.
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_completeStep != step )
                continue;
            FrameJob* const pJob = entry._pService->findFrameJob();
            if ( pJob != nullptr && pJob->isRunningInBackground() == false )
            {
                const ScopedFrameProfile serviceScope{ entry._completeScopeID }; // 서비스 구간은 기다림까지 센다
                SW_PROFILE_SCOPE( "GT.Scene.serviceJob.wait" );
                pJob->wait();
            }
        }
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_completeStep != step )
                continue;
            const FrameJob* const pJob = entry._pService->findFrameJob();
            if ( pJob != nullptr && pJob->isRunningInBackground() )
                continue;
            const ScopedFrameProfile serviceScope{ entry._completeScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() };
            entry._pService->completeFrameJob();
        }
    }

    void SceneSubsystemList::update( SceneFrameStep step, GameSeconds deltaTime )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._pRegistration->_frameStep != step )
                continue;
            const ScopedFrameProfile serviceScope{ entry._updateScopeID };
            const ScopedMemoryTag    serviceMemoryTag{ entry._pService->getSubsystemMemoryTag() }; // 서비스가 태그를 적지 않는다(물리 · 내비게이션은 형식이 가린다)
            entry._pService->update( deltaTime );
        }
    }
} // namespace sw
