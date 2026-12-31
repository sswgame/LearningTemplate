#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUInstanceMotionHistory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/span.h"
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

    void GPUInstanceMotionHistory::update( const vector<GPUInstance>& listInstance, const vector<uint32>& listChangedSlot )
    {
        wait(); // 앞 계산이 아래 작업 배열을 읽고 쓴다
        const uint32 slotCount = static_cast<uint32>( listInstance.size() );
        // 바뀐 칸은 돌아가기 전에 옮겨 담는다 — 부른 쪽 목록이 계산이 끝날 때까지 살아 있지 않아도 된다.
        const span<const uint32> listChanged = listChangedSlot;
        VectorUtil::resizeForOverwrite( _listChangedScratch, listChanged.size() );
        uint32* pWrite = _listChangedScratch.data();
        for ( const uint32 slot : listChanged )
        {
            if ( slot >= slotCount )
                continue;
            *pWrite = slot;
            ++pWrite;
        }
        VectorUtil::resizeForOverwrite( _listChangedScratch, static_cast<size_t>( pWrite - _listChangedScratch.data() ) );
        _pListJobInstance = &listInstance;
        _job.launch( SW_DELEGATE_METHOD( Delegate<void()>, &GPUInstanceMotionHistory::runUpdate, this ) );
    }

    void GPUInstanceMotionHistory::runUpdate()
    {
        SW_PROFILE_SCOPE( "RT.GPUScene.motionHistory" );
        using Internal                          = GPUInstanceMotionHistoryInternal;
        const vector<GPUInstance>& listInstance = *_pListJobInstance;
        const uint32               slotCount    = static_cast<uint32>( listInstance.size() );
        const uint32               oldCount     = static_cast<uint32>( _listKey.size() );
        for ( uint32 slot = oldCount; slot < slotCount; ++slot )
        {
            _listChangedScratch.push_back( slot );
        }
        VectorUtil::sortUnique( _listChangedScratch );

        // 1) 사라진 꼬리가 들고 있던 열쇠를 배열을 줄이기 전에 적는다.
        _mapReleasedWorld.clear();
        for ( uint32 slot = slotCount; slot < oldCount; ++slot )
        {
            recordReleasedKey( slot );
        }
        _listKey.resize( slotCount, 0u );
        _listWorld.resize( slotCount, Internal::makeNoHistory() );
        _listPreviousWorld.resize( slotCount, Internal::makeNoHistory() );
        _dirty.resize( slotCount );
        for ( uint32 slot = oldCount; slot < slotCount; ++slot )
        {
            _dirty.mark( slot ); // 새 칸의 GPU 내용은 모른다
        }

        // 작업자는 컨테이너를 만지지 않는다. 입력 · 칸 배열은 포인터로 읽고 제 칸에만 쓰며, 공유 쓰기(바뀐 칸 장부 · 해시)는 표시를 보고 뒤에서 한다.
        const GPUInstance* const pInstance = listInstance.data();
        uint64* const            pKey      = _listKey.data();
        float4x4* const          pWorld    = _listWorld.data();
        float4x4* const          pPrevious = _listPreviousWorld.data();

        // 2) 지난번에 바뀐 칸 — 이번에 그대로면 멈춘 것이라 지난 행렬이 이번 행렬이다(이번에도 바뀐 칸은 3 이 다시 적는다). 3 이 `_listWorld` 를 덮기 전에 끝낸다.
        const uint32* const pLastSlot = _listLastChangedSlot.data();
        _listSlotResult.assign( _listLastChangedSlot.size(), GPUMotionSlotFlag::None );
        EngineThreadAccess::parallelFor( span<GPUMotionSlotFlag>( _listSlotResult ), ParallelSchedule::byCost(), [=]( uint32 index, GPUMotionSlotFlag& result )
        {
            const uint32 slot = pLastSlot[index];
            if ( slot < slotCount && Internal::replaceIfDifferent( pPrevious[slot], pKey[slot] != 0 ? pWorld[slot] : Internal::makeNoHistory() ) )
                result = GPUMotionSlotFlag::PreviousChanged;
        } );
        markDirtyResults( _listLastChangedSlot );

        // 3) 이번에 바뀐 칸. 열쇠가 그대로인 칸(움직임의 대부분)은 제 칸의 지난 행렬이라 해시가 필요 없다. 열쇠가 바뀐 칸은 표시만 한다.
        //    열쇠는 컴포넌트 일련번호라 인스턴스마다 하나다(`MeshComponent::getMotionHistoryKey`) — 같은 열쇠가 두 칸에 있지 않다.
        const uint32* const pChangedSlot = _listChangedScratch.data();
        _listSlotResult.assign( _listChangedScratch.size(), GPUMotionSlotFlag::None );
        EngineThreadAccess::parallelFor( span<GPUMotionSlotFlag>( _listSlotResult ), ParallelSchedule::byCost(), [=]( uint32 index, GPUMotionSlotFlag& result )
        {
            const uint32       slot     = pChangedSlot[index];
            const GPUInstance& instance = pInstance[slot];
            const uint64       key      = Internal::computeHistoryKey( instance );
            if ( key != pKey[slot] )
            {
                result = GPUMotionSlotFlag::KeyChanged;
                return;
            }
            const float4x4 previousWorld = key != 0 ? pWorld[slot] : Internal::makeNoHistory();
            if ( key != 0 && Memory::compare( &previousWorld, &instance._world, sizeof( float4x4 ) ) != 0 )
                result = GPUMotionSlotFlag::Moved;
            pWorld[slot] = instance._world;
            if ( Internal::replaceIfDifferent( pPrevious[slot], previousWorld ) )
                result |= GPUMotionSlotFlag::PreviousChanged;
        } );
        markDirtyResults( _listChangedScratch );

        // 4) 열쇠가 바뀐 칸 — 떠나는 열쇠를 모두 적은 뒤에 새 열쇠를 찾는다(칸을 옮긴 물체가 이어받는다). 그리지 않은 물체가 오래된 행렬로 긴 속도를 내지 않게 나머지는 버린다.
        bool                                bAnyMotion   = false;
        const span<const GPUMotionSlotFlag> listResult   = _listSlotResult;
        const uint32                        changedCount = static_cast<uint32>( listResult.size() );
        for ( uint32 index = 0; index < changedCount; ++index )
        {
            bAnyMotion = bAnyMotion || EnumUtil::hasAnyFlag( listResult[index], GPUMotionSlotFlag::Moved );
            if ( EnumUtil::hasAnyFlag( listResult[index], GPUMotionSlotFlag::KeyChanged ) )
                recordReleasedKey( pChangedSlot[index] );
        }
        for ( uint32 index = 0; index < changedCount; ++index )
        {
            if ( EnumUtil::hasAnyFlag( listResult[index], GPUMotionSlotFlag::KeyChanged ) == false )
                continue;
            const uint32       slot     = pChangedSlot[index];
            const GPUInstance& instance = listInstance[slot];
            const uint64       key      = Internal::computeHistoryKey( instance );
            _listKey[slot]              = key;
            _listWorld[slot]            = instance._world;
            const auto found            = key != 0 ? _mapReleasedWorld.find( key ) : _mapReleasedWorld.end();
            if ( found == _mapReleasedWorld.end() )
            {
                writePrevious( slot, Internal::makeNoHistory() ); // 처음 본 열쇠(생성 · 순간이동 · 다시 보임) — 속도는 카메라 움직임뿐
                continue;
            }
            writePrevious( slot, found->second );
            bAnyMotion = bAnyMotion || Memory::compare( &found->second, &instance._world, sizeof( float4x4 ) ) != 0;
        }
        _listLastChangedSlot.swap( _listChangedScratch );
        _bObjectMotion = bAnyMotion ? SW_TRUE : SW_FALSE;
    }

    void GPUInstanceMotionHistory::markDirtyResults( const vector<uint32>& listSlot )
    {
        const span<const GPUMotionSlotFlag> listResult = _listSlotResult;
        const span<const uint32>            listSource = listSlot;
        VectorUtil::resizeForOverwrite( _listDirtyScratch, listResult.size() );
        uint32* pWrite = _listDirtyScratch.data();
        for ( size_t index = 0; index < listResult.size(); ++index )
        {
            if ( EnumUtil::hasAnyFlag( listResult[index], GPUMotionSlotFlag::PreviousChanged ) == false )
                continue;
            *pWrite = listSource[index];
            ++pWrite;
        }
        VectorUtil::resizeForOverwrite( _listDirtyScratch, static_cast<size_t>( pWrite - _listDirtyScratch.data() ) );
        _dirty.markAll( _listDirtyScratch );
    }

    void GPUInstanceMotionHistory::recordReleasedKey( uint32 slot )
    {
        if ( _listKey[slot] != 0 )
            _mapReleasedWorld.insert_or_assign( _listKey[slot], _listWorld[slot] );
    }

    void GPUInstanceMotionHistory::writePrevious( uint32 slot, const float4x4& previousWorld )
    {
        if ( GPUInstanceMotionHistoryInternal::replaceIfDifferent( _listPreviousWorld[slot], previousWorld ) )
            _dirty.mark( slot );
    }

    void GPUInstanceMotionHistory::reset()
    {
        wait();
        _bObjectMotion = SW_FALSE;
        _listKey.clear();
        _listWorld.clear();
        _listPreviousWorld.clear();
        _listLastChangedSlot.clear();
        _mapReleasedWorld.clear();
        _dirty.reset();
    }
} // namespace sw
