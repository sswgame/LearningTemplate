// GPUSceneSlotStateTest — 칸 비교와 움직임 기록을 워커에 넘긴 결과가 그 자리에서 차례로 한 것과 비트까지 같고, 읽는 · 버리는 함수가 스스로 기다리는가입니다(nogpu).
#include "pch.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSlotState.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestInstance.h"

SW_TEST_FILE_BEGIN( TestGPUSceneSlotState )

using namespace sw;

namespace
{
    struct SlotStateTestUtil
    {
        static constexpr uint32 kSlotCount = 20000u; ///< 칸 비교 · 움직임 계산이 나뉘는 수

        static bool hasWorkers() { return engine::EngineScopeUtil::isEveryEngineSubsystemBound() && engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().getWorkerCount() > 0; }

        static vector<GPUInstance> makeInstances()
        {
            vector<GPUInstance> listInstance;
            for ( uint32 index = 0; index < kSlotCount; ++index )
            {
                GPUInstance instance = test::GPUTestInstance::makeAt( static_cast<float32>( index ) );
                instance.setMotionKey( static_cast<uint64>( index + 1u ) << 16 );
                listInstance.push_back( instance );
            }
            return listInstance;
        }

        /** @brief 칸 @p step 걸러 하나씩 옮깁니다. */
        static void move( vector<GPUInstance>& inoutListInstance, uint32 step )
        {
            for ( size_t index = 0; index < inoutListInstance.size(); index += step )
            {
                inoutListInstance[index]._world._41 += 1.0f;
            }
        }

        static GPUSceneSnapshot makeSnapshot( const vector<GPUInstance>& listInstance )
        {
            GPUSceneSnapshot snapshot{};
            snapshot._pListInstance = make_shared<const vector<GPUInstance>>( listInstance );
            return snapshot;
        }
    };

    /** @brief 같은 일을 그 자리에서 차례로 하는 기준입니다. */
    struct InlineSlotState
    {
        GPUSceneSlotBuffer       _slots;
        GPUInstanceMotionHistory _history;
        vector<uint32>           _listChanged;

        void update( const GPUSceneSnapshot& snapshot, bool bContentChanged )
        {
            if ( bContentChanged )
                _slots.apply( snapshot.getInstances(), snapshot._listDirtyInstanceRange, snapshot._bAllInstancesDirty != SW_FALSE );
            _slots.takeChangedSlots( _listChanged );
            _history.update( _slots.getSlots(), _listChanged );
        }

        bool matches( GPUSceneSlotState& state )
        {
            // 움직였는지부터 읽는다 — 띄우자마자 처음 부르는 접근자다(패스 고르기와 같은 차례).
            const bool                 bSameMotion  = state.getMotionHistory().hasObjectMotion() == _history.hasObjectMotion();
            const vector<GPUInstance>& listSlot     = state.getSlots();
            const vector<float4x4>&    listPrevious = state.getMotionHistory().getPreviousWorlds();
            const bool                 bSameCount   = listSlot.size() == _slots.getSlots().size() && listPrevious.size() == _history.getPreviousWorlds().size();
            if ( bSameMotion == false || bSameCount == false )
                return false;
            const bool bSameDirty = state.getDirtySlots().getCount() == _slots.getDirtySlots().getCount() &&
                                    state.getMotionHistory().getDirtySlots().getCount() == _history.getDirtySlots().getCount();
            return bSameDirty && Memory::compare( listSlot.data(), _slots.getSlots().data(), listSlot.size() * sizeof( GPUInstance ) ) == 0 &&
                   Memory::compare( listPrevious.data(), _history.getPreviousWorlds().data(), listPrevious.size() * sizeof( float4x4 ) ) == 0;
        }
    };
} // namespace

/**
 * @brief [GPUSceneSlotStateTest] 처음 · 움직임 · 내용이 그대로인 프레임 · 줄어든 프레임마다 워커 결과가 그 자리에서 한 것과 비트까지 같다
 * @details 변이: 기록이 비교보다 먼저 돌면 움직인 프레임의 사본 · 올릴 칸이, 내용이 그대로인 프레임에 기록이 나아가지 않으면 지난 행렬이 다르다. 접근자가 기다리지 않으면 덜 끝난 값을 읽는다.
 */
SW_TEST_CASE( GPUSceneSlotStateTest, LaunchedFramesMatchInlineFrames )
{
    using Util = SlotStateTestUtil;
    SW_REQUIRE_TRUE( Util::hasWorkers() ); // 아니면 그 자리에서 돌아 늘 같다
    GPUSceneSlotState   state;
    InlineSlotState     inlineState;
    vector<GPUInstance> listInstance = Util::makeInstances();
    for ( uint32 frame = 0; frame < 6u; ++frame )
    {
        const bool bContentChanged = frame != 3u;
        if ( frame == 1u || frame == 2u )
            Util::move( listInstance, 3u );
        if ( frame == 4u )
            listInstance.resize( Util::kSlotCount - 500u );
        const GPUSceneSnapshot snapshot = Util::makeSnapshot( listInstance );
        state.launchUpdate( snapshot, bContentChanged );
        inlineState.update( snapshot, bContentChanged );
        SW_EXPECT_TRUE( inlineState.matches( state ) );
    }
}

/**
 * @brief [GPUSceneSlotStateTest] 결과를 읽지 않고 잇달아 넘겨도 · 비워도 · 넘긴 채 소멸해도 앞 일이 끝난 뒤에 이어진다
 * @details 변이: `launchUpdate` · `reset` · 소멸이 기다리지 않으면 도는 계산의 배열을 함께 고쳐 마지막 값이 다르거나 죽는다. `GPUScene` 이 스냅샷을 맞바꾸기 전에 기다리지 않으면 놓인 인스턴스를 읽는다.
 */
SW_TEST_CASE( GPUSceneSlotStateTest, UnreadFramesAreJoinedByTheNextOne )
{
    using Util = SlotStateTestUtil;
    SW_REQUIRE_TRUE( Util::hasWorkers() );
    vector<GPUInstance>      listInstance = Util::makeInstances();
    vector<GPUSceneSnapshot> listSnapshot; // 넘긴 스냅샷은 기다릴 때까지 산다(`GPUSceneSlotState` 보다 먼저 선언)
    for ( uint32 frame = 0; frame < 4u; ++frame )
    {
        Util::move( listInstance, 2u );
        listSnapshot.push_back( Util::makeSnapshot( listInstance ) );
    }
    GPUSceneSlotState state;
    InlineSlotState   inlineState;
    for ( const GPUSceneSnapshot& snapshot : listSnapshot )
    {
        state.launchUpdate( snapshot, true );
        inlineState.update( snapshot, true );
    }
    SW_EXPECT_TRUE( inlineState.matches( state ) );

    state.launchUpdate( listSnapshot[0], true );
    state.reset();
    SW_EXPECT_TRUE( state.getSlots().empty() );
    SW_EXPECT_TRUE( state.getMotionHistory().getPreviousWorlds().empty() );
    SW_EXPECT_FALSE( state.getMotionHistory().hasObjectMotion() );

    // 씬은 받은 스냅샷을 다음 것과 맞바꾼다 — 돌려받은 자리는 이 되풀이가 끝날 때 놓인다.
    GPUScene scene;
    uint64   exportSerial{ 0 };
    for ( const GPUSceneSnapshot& source : listSnapshot )
    {
        GPUSceneSnapshot snapshot{};
        snapshot._pListInstance = make_shared<const vector<GPUInstance>>( source.getInstances() );
        snapshot._exportSerial  = ++exportSerial;
        scene.applyCPUSnapshot( snapshot );
    }
    SW_EXPECT_TRUE( scene.hasObjectMotion() );

    state.launchUpdate( listSnapshot[1], true ); // 띄운 채 소멸한다 — 소멸이 기다린다
}

SW_TEST_FILE_END()
