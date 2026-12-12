#include "pch.h"

#include "Engine/Object/GameObject/Tick/SceneFrameSystemList.h"

#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 같은 파도의 워커 스레드 묶음입니다 — 구간마다 시스템의 `runOnAnyThread` 를 잡 컨텍스트(매니저 읽기 전용 + 틱 뒤 큐)로 부른다. */
        struct FrameSystemParallelJob
        {
            const GameObjectManager*        _pManager;
            StructuralChangeBuffer*         _pCommandBuffer;
            const FrameSystemParallelEntry* _arrEntry;
            float32                         _deltaTime;

            void runRange( uint32 start, uint32 end ) const
            {
                SceneJobContext context{ *_pManager, *_pCommandBuffer, GameSeconds{ _deltaTime } };
                for ( uint32 jobIndex = start; jobIndex < end; ++jobIndex )
                {
                    const ScopedFrameProfile systemScope{ _arrEntry[jobIndex]._scopeID };
                    _arrEntry[jobIndex]._pSystem->runOnAnyThread( context );
                }
            }
        };
    } // namespace

    void FrameSystemParallelPlan::build( span<const SceneFrameAccess> listAccess )
    {
        // 파도 벡터는 비우되 안의 용량은 프레임 사이에 둔다(`_listSystem` 만 비운다).
        for ( FrameSystemWave& wave : _listWave )
        {
            wave._listSystem.clear();
        }
        uint32 waveCount = 0;
        // 앞 시스템의 파도 번호 — 계획은 입력 순서로 한 번 훑어 만든다(앞 시스템이 이미 정해져 있다).
        vector<uint32>& listWaveOf = _listWaveOf;
        listWaveOf.clear();
        listWaveOf.reserve( listAccess.size() );
        for ( size_t systemIndex = 0; systemIndex < listAccess.size(); ++systemIndex )
        {
            uint32 wave = 0;
            for ( size_t earlierIndex = 0; earlierIndex < systemIndex; ++earlierIndex )
            {
                if ( listAccess[earlierIndex].hasConflictWith( listAccess[systemIndex] ) )
                    wave = MathUtil::max( wave, listWaveOf[earlierIndex] + 1 );
            }
            listWaveOf.push_back( wave );
            if ( _listWave.size() <= wave )
                _listWave.resize( wave + 1 );
            _listWave[wave]._listSystem.push_back( static_cast<uint32>( systemIndex ) );
            waveCount = MathUtil::max( waveCount, wave + 1 );
        }
        _listWave.resize( waveCount );
    }

    SceneFrameSystemList::SceneFrameSystemList()
        : _listEntry{}
        , _parallelPlan{}
        , _listAccess{}
        , _listParallelJob{}
        , _listRetired{}
        , _bRunning{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SceneFrameSystemList::~SceneFrameSystemList() = default;

    ISceneFrameSystem* SceneFrameSystemList::find( const hashed_string& key ) const
    {
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._pSystem != nullptr && entry._key == key )
                return entry._pSystem.get();
        }
        return nullptr;
    }

    ISceneFrameSystem* SceneFrameSystemList::findLast() const
    {
        return _listEntry.empty() ? nullptr : _listEntry.back()._pSystem.get();
    }

    bool SceneFrameSystemList::add( const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem )
    {
        if ( pSystem == nullptr || find( key ) != nullptr )
            return false;
        // 붙인 순서가 실행 순서다 — 이미 붙은 시스템이 이번 프레임의 값을 보아야 하는 종류를 새 시스템이 쓰면, 쓰는 쪽이 읽는 쪽 뒤에 서게 되므로 붙이지 않는다.
        // 워커에서 돌 시스템은 오브젝트 · 컴포넌트를 만들거나 지울 수 없다(생성 · 파괴는 게임 스레드 전용이다) — 구조를 쓰는 시스템이 병렬 안전을 선언하면 모순이라 붙이지 않는다.
        const SceneFrameAccess newAccess = pSystem->getFrameAccess();
        if ( pSystem->findParallelSystem() != nullptr && newAccess._writes.contains( SceneDataKind::Structure ) )
        {
            SW_LOG_ERROR_ID( "FrameSystem.ParallelStructure", "Frame system '%#' is rejected: it declares itself lane-safe (worker thread) but writes Structure", key.c_str() );
            return false;
        }
        const SceneDataKindSet newWrites = newAccess._writes;
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._pSystem == nullptr )
                continue;
            const SceneDataKind conflictKind = entry._pSystem->getFrameAccess()._reads.intersect( newWrites ).getFirstKind();
            if ( conflictKind == SceneDataKind::Count )
                continue;
            SW_LOG_ERROR_ID( "FrameSystem.AccessOrder", "Frame system '%#' is rejected: it writes %# but the attached system '%#' reads it and would run first (attach the writer before the reader)",
                             key.c_str(), getEnumName( conflictKind ), entry._key.c_str() );
            return false;
        }
        _listEntry.push_back( Entry{ key, std::move( pSystem ), FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.frameSystem.", key.c_str(), nullptr, __func__, __FILE__, __LINE__ ) } );
        return true;
    }

    void SceneFrameSystemList::remove( const hashed_string& key )
    {
        for ( auto it = _listEntry.begin(); it != _listEntry.end(); ++it )
        {
            if ( it->_pSystem == nullptr || it->_key != key )
                continue;
            // 도는 중이면 객체는 단계가 끝날 때까지 살려 두고 빈 칸만 남긴다(지금 도는 시스템일 수 있고, 지우면 뒤 칸의 자리가 당겨진다).
            if ( _bRunning == SW_TRUE )
            {
                _listRetired.push_back( std::move( it->_pSystem ) );
                it->_key = hashed_string{};
            }
            else
            {
                _listEntry.erase( it );
            }
            return;
        }
    }

    void SceneFrameSystemList::clear()
    {
        _listEntry.clear();
        _listRetired.clear();
    }

    void SceneFrameSystemList::run( GameObjectManager& manager, StructuralChangeBuffer& commandBuffer, float32 deltaTime )
    {
        _bRunning          = SW_TRUE;
        const size_t count = _listEntry.size();
        // 파도 계획 — 붙인 순서를 지키되 접근이 겹치지 않는 시스템끼리 한 파도에 묶는다(`FrameSystemParallelPlan`). 뗀 칸은 빈 접근이라 아무와도 겹치지 않는다.
        // 파도는 차례로 돌고, 같은 파도의 병렬 시스템(`ISceneParallelFrameSystem`)은 `TaskSubsystem` 가 병렬로 돌린다.
        _listAccess.clear();
        for ( size_t systemIndex = 0; systemIndex < count; ++systemIndex )
        {
            const ISceneFrameSystem* pSystem = _listEntry[systemIndex]._pSystem.get();
            _listAccess.push_back( pSystem != nullptr ? pSystem->getFrameAccess() : SceneFrameAccess{} );
        }
        _parallelPlan.build( span<const SceneFrameAccess>( _listAccess.data(), _listAccess.size() ) );
        for ( const FrameSystemWave& wave : _parallelPlan._listWave )
        {
            _listParallelJob.clear();
            for ( const uint32 systemIndex : wave._listSystem )
            {
                ISceneFrameSystem* pSystem = _listEntry[systemIndex]._pSystem.get();
                if ( pSystem == nullptr )
                    continue;
                // 워커로 보내지 않는 것은 이 스레드가 먼저 돈다 — 같은 파도의 다른 시스템과 접근이 겹치지 않으므로 순서는 결과에 영향이 없다.
                const ProfileScopeID       scopeID         = _listEntry[systemIndex]._scopeID;
                ISceneParallelFrameSystem* pParallelSystem = pSystem->findParallelSystem();
                if ( pParallelSystem != nullptr )
                {
                    _listParallelJob.push_back( FrameSystemParallelEntry{ pParallelSystem, scopeID } );
                }
                else
                {
                    const ScopedFrameProfile systemScope{ scopeID };
                    pSystem->runMain( manager, deltaTime );
                }
            }
            if ( _listParallelJob.empty() )
                continue;
            // 병렬 시스템 하나뿐이면 나눌 일이 없다(`serialThreshold` 2). 본문은 시스템 포인터만 읽는다 — 이 목록은 파도가 끝날 때까지 바뀌지 않는다.
            // 워커는 트랜스폼 캐시를 읽기만 해야 한다 — 더티 노드를 읽으면 `SceneComponent::ensureWorldCache` 가 계층을 합성해 쓰므로, 트랜스폼을 읽는 병렬 시스템이
            // 둘 이상 같이 돌기 전에 게임 스레드가 한 번 펼쳐 둔다(이 파도의 다른 시스템은 선언상 트랜스폼을 쓰지 않는다).
            if ( _listParallelJob.size() >= 2 && manager.hasDirtySceneTransforms() )
            {
                for ( const uint32 systemIndex : wave._listSystem )
                {
                    const SceneFrameAccess& parallelAccess  = _listAccess[systemIndex];
                    const bool              bParallel       = _listEntry[systemIndex]._pSystem != nullptr && _listEntry[systemIndex]._pSystem->findParallelSystem() != nullptr;
                    const bool              bReadsTransform = parallelAccess._reads.contains( SceneDataKind::Transform ) || parallelAccess._readsPrevious.contains( SceneDataKind::Transform );
                    if ( bParallel && bReadsTransform )
                    {
                        manager.flushSceneTransforms();
                        break;
                    }
                }
            }
            FrameSystemParallelJob job{ &manager, &commandBuffer, _listParallelJob.data(), deltaTime };
            engine::parallelFor( static_cast<uint32>( _listParallelJob.size() ), ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &FrameSystemParallelJob::runRange, &job ) );
        }
        _bRunning = SW_FALSE;
        compactRetired();
    }

    void SceneFrameSystemList::compactRetired()
    {
        if ( _listRetired.empty() )
            return;
        size_t keptCount = 0;
        for ( size_t systemIndex = 0; systemIndex < _listEntry.size(); ++systemIndex )
        {
            if ( _listEntry[systemIndex]._pSystem == nullptr )
                continue;
            if ( keptCount != systemIndex )
                _listEntry[keptCount] = std::move( _listEntry[systemIndex] );
            ++keptCount;
        }
        _listEntry.resize( keptCount );
        _listRetired.clear();
    }
} // namespace sw
