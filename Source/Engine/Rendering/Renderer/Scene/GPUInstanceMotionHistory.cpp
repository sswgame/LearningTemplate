#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUInstanceMotionHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        struct GPUInstanceMotionHistoryInternal
        {
            /** @brief 모두 0 — `_44` 가 0 이라 "기록 없음" 이다(isNoHistory). */
            static float4x4 makeNoHistory() { return float4x4{ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }; }

            // 병렬 본문이 칸마다 남기는 표시입니다.
            static constexpr uint8 kPreviousChanged = 1u << 0; ///< 지난 행렬이 바뀌어 올려야 한다
            static constexpr uint8 kMoved           = 1u << 1; ///< 기록 있는 물체가 움직였다
            static constexpr uint8 kKeyChanged      = 1u << 2; ///< 열쇠가 바뀌었다 — 해시를 거쳐 직렬로 처리한다

            /** @brief GPU 가 월드 행렬을 고쳐 쓰는 회전 인스턴스(instance_animation)는 CPU 의 행렬이 그린 행렬이 아니다 — 열쇠 0(기록 없음)입니다. */
            static uint64 computeHistoryKey( const GPUInstance& instance ) { return instance._spinSeed == 0 ? instance.getMotionKey() : 0; }

            /** @brief @p inoutStored 가 @p value 와 비트로 다르면 바꾸고 true 입니다. */
            static bool replaceIfDifferent( float4x4& inoutStored, const float4x4& value )
            {
                if ( Memory::compare( &inoutStored, &value, sizeof( float4x4 ) ) == 0 )
                    return false;
                inoutStored = value;
                return true;
            }
        };
    } // namespace

    void GPUInstanceMotionHistory::update( const vector<GPUInstance>& instances, const vector<uint32>& changedSlots )
    {
        wait(); // 앞 계산이 아래 작업 배열을 읽고 쓴다
        const uint32 slotCount = static_cast<uint32>( instances.size() );
        // 바뀐 칸은 돌아가기 전에 옮겨 담는다 — 부른 쪽 목록이 계산이 끝날 때까지 살아 있지 않아도 된다.
        _changedScratchList.clear();
        for ( const uint32 slot : changedSlots )
        {
            if ( slot < slotCount )
                _changedScratchList.push_back( slot );
        }
        _pJobInstance = &instances;
        _job.launch( SW_DELEGATE_METHOD( Delegate<void()>, &GPUInstanceMotionHistory::runUpdate, this ) );
    }

    void GPUInstanceMotionHistory::runUpdate()
    {
        SW_PROFILE_SCOPE( "RT.GPUScene.motionHistory" );
        using Internal                       = GPUInstanceMotionHistoryInternal;
        const vector<GPUInstance>& instances = *_pJobInstance;
        const uint32               slotCount = static_cast<uint32>( instances.size() );
        const uint32               oldCount  = static_cast<uint32>( _keys.size() );
        for ( uint32 slot = oldCount; slot < slotCount; ++slot )
        {
            _changedScratchList.push_back( slot );
        }
        VectorUtil::sortUnique( _changedScratchList );

        // 1) 사라진 꼬리가 들고 있던 열쇠를 배열을 줄이기 전에 적는다.
        _releasedWorldMap.clear();
        for ( uint32 slot = slotCount; slot < oldCount; ++slot )
        {
            recordReleasedKey( slot );
        }
        _keys.resize( slotCount, 0u );
        _worlds.resize( slotCount, Internal::makeNoHistory() );
        _previousWorlds.resize( slotCount, Internal::makeNoHistory() );
        _dirty.resize( slotCount );
        for ( uint32 slot = oldCount; slot < slotCount; ++slot )
        {
            _dirty.mark( slot ); // 새 칸의 GPU 내용은 모른다
        }

        // 작업자는 컨테이너를 만지지 않는다. 입력 · 칸 배열은 포인터로 읽고 제 칸에만 쓰며, 공유 쓰기(바뀐 칸 장부 · 해시)는 표시를 보고 뒤에서 한다.
        const GPUInstance* const pInstance = instances.data();
        uint64* const            pKey      = _keys.data();
        float4x4* const          pWorld    = _worlds.data();
        float4x4* const          pPrevious = _previousWorlds.data();

        // 2) 지난번에 바뀐 칸 — 이번에 그대로면 멈춘 것이라 지난 행렬이 이번 행렬이다(이번에도 바뀐 칸은 3 이 다시 적는다). 3 이 `_worlds` 를 덮기 전에 끝낸다.
        const uint32* const pLastSlot = _lastChangedSlots.data();
        _slotResults.assign( _lastChangedSlots.size(), uint8{ 0 } );
        engine::parallelFor( span<uint8>( _slotResults ), ParallelSchedule::byCost(), [=]( uint32 index, uint8& result )
        {
            const uint32 slot = pLastSlot[index];
            if ( slot < slotCount && Internal::replaceIfDifferent( pPrevious[slot], pKey[slot] != 0 ? pWorld[slot] : Internal::makeNoHistory() ) )
                result = Internal::kPreviousChanged;
        } );
        markDirtyResults( _lastChangedSlots );

        // 3) 이번에 바뀐 칸. 열쇠가 그대로인 칸(움직임의 대부분)은 제 칸의 지난 행렬이라 해시가 필요 없다. 열쇠가 바뀐 칸은 표시만 한다.
        //    열쇠는 컴포넌트 일련번호라 인스턴스마다 하나다(`MeshComponent::getMotionHistoryKey`) — 같은 열쇠가 두 칸에 있지 않다.
        const uint32* const pChangedSlot = _changedScratchList.data();
        _slotResults.assign( _changedScratchList.size(), uint8{ 0 } );
        engine::parallelFor( span<uint8>( _slotResults ), ParallelSchedule::byCost(), [=]( uint32 index, uint8& result )
        {
            const uint32       slot     = pChangedSlot[index];
            const GPUInstance& instance = pInstance[slot];
            const uint64       key      = Internal::computeHistoryKey( instance );
            if ( key != pKey[slot] )
            {
                result = Internal::kKeyChanged;
                return;
            }
            const float4x4 previousWorld = key != 0 ? pWorld[slot] : Internal::makeNoHistory();
            if ( key != 0 && Memory::compare( &previousWorld, &instance._world, sizeof( float4x4 ) ) != 0 )
                result = Internal::kMoved;
            pWorld[slot] = instance._world;
            if ( Internal::replaceIfDifferent( pPrevious[slot], previousWorld ) )
                result |= Internal::kPreviousChanged;
        } );
        markDirtyResults( _changedScratchList );

        // 4) 열쇠가 바뀐 칸 — 떠나는 열쇠를 모두 적은 뒤에 새 열쇠를 찾는다(칸을 옮긴 물체가 이어받는다). 그리지 않은 물체가 오래된 행렬로 긴 속도를 내지 않게 나머지는 버린다.
        bool         bAnyMotion   = false;
        const uint32 changedCount = static_cast<uint32>( _changedScratchList.size() );
        for ( uint32 index = 0; index < changedCount; ++index )
        {
            bAnyMotion = bAnyMotion || ( _slotResults[index] & Internal::kMoved ) != 0;
            if ( ( _slotResults[index] & Internal::kKeyChanged ) != 0 )
                recordReleasedKey( _changedScratchList[index] );
        }
        for ( uint32 index = 0; index < changedCount; ++index )
        {
            if ( ( _slotResults[index] & Internal::kKeyChanged ) == 0 )
                continue;
            const uint32       slot     = _changedScratchList[index];
            const GPUInstance& instance = instances[slot];
            const uint64       key      = Internal::computeHistoryKey( instance );
            _keys[slot]                 = key;
            _worlds[slot]               = instance._world;
            const auto found            = key != 0 ? _releasedWorldMap.find( key ) : _releasedWorldMap.end();
            if ( found == _releasedWorldMap.end() )
            {
                writePrevious( slot, Internal::makeNoHistory() ); // 처음 본 열쇠(생성 · 순간이동 · 다시 보임) — 속도는 카메라 움직임뿐
                continue;
            }
            writePrevious( slot, found->second );
            bAnyMotion = bAnyMotion || Memory::compare( &found->second, &instance._world, sizeof( float4x4 ) ) != 0;
        }
        _lastChangedSlots.swap( _changedScratchList );
        _bObjectMotion = bAnyMotion ? SW_TRUE : SW_FALSE;
    }

    void GPUInstanceMotionHistory::markDirtyResults( const vector<uint32>& slotList )
    {
        const uint32 count = static_cast<uint32>( _slotResults.size() );
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( ( _slotResults[index] & GPUInstanceMotionHistoryInternal::kPreviousChanged ) != 0 )
                _dirty.mark( slotList[index] );
        }
    }

    void GPUInstanceMotionHistory::recordReleasedKey( uint32 slot )
    {
        if ( _keys[slot] != 0 )
            _releasedWorldMap.insert_or_assign( _keys[slot], _worlds[slot] );
    }

    void GPUInstanceMotionHistory::writePrevious( uint32 slot, const float4x4& previousWorld )
    {
        if ( GPUInstanceMotionHistoryInternal::replaceIfDifferent( _previousWorlds[slot], previousWorld ) )
            _dirty.mark( slot );
    }

    void GPUInstanceMotionHistory::reset()
    {
        wait();
        _bObjectMotion = SW_FALSE;
        _keys.clear();
        _worlds.clear();
        _previousWorlds.clear();
        _lastChangedSlots.clear();
        _releasedWorldMap.clear();
        _dirty.reset();
    }
} // namespace sw
