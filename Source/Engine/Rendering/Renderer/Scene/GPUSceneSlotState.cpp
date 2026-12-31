#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotState.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    void GPUSceneSlotState::launchUpdate( const GPUSceneSnapshot& snapshot, bool bContentChanged )
    {
        wait(); // 앞 일이 아래 멤버를 읽는다
        _pSnapshot       = &snapshot;
        _bContentChanged = bContentChanged ? SW_TRUE : SW_FALSE;
        _job.launch( SW_DELEGATE_METHOD( Delegate<void()>, &GPUSceneSlotState::runUpdate, this ) );
    }

    void GPUSceneSlotState::runUpdate()
    {
        if ( _bContentChanged == SW_TRUE )
        {
            SW_PROFILE_SCOPE( "RT.GPUScene.slotInstances" );
            // 스냅샷이 칸 순이다 — 바뀐 칸 구간만 견주어 받는다(배치를 다시 나눈 빌드는 "전체" 라 모든 칸을 견주되 내용이 같은 칸은 올리지 않는다).
            _slotBuffer.apply( _pSnapshot->getInstances(), _pSnapshot->_listDirtyInstanceRange, _pSnapshot->_bAllInstancesDirty != SW_FALSE );
        }
        // 칸 순이다 — 정점 셰이더가 칸 번호로 지난 행렬을 읽는다(binding.hlsli `InstanceData::loadPreviousWorld`). 구멍은 열쇠가 0 이라 기록이 없다.
        _slotBuffer.takeChangedSlots( _listChangedSlot );
        _motionHistory.update( _slotBuffer.getSlots(), _listChangedSlot );
    }

    const vector<GPUInstance>& GPUSceneSlotState::getSlots() const
    {
        wait();
        return _slotBuffer.getSlots();
    }

    GPUSceneDirtySlots& GPUSceneSlotState::getDirtySlots()
    {
        wait();
        return _slotBuffer.getDirtySlots();
    }

    GPUInstanceMotionHistory& GPUSceneSlotState::getMotionHistory()
    {
        wait();
        return _motionHistory;
    }

    const GPUInstanceMotionHistory& GPUSceneSlotState::getMotionHistory() const
    {
        wait();
        return _motionHistory;
    }

    void GPUSceneSlotState::reset()
    {
        wait();
        _slotBuffer.reset();
        _motionHistory.reset();
    }
} // namespace sw
