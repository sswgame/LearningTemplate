/**
 * @file PassVisibilityReadback.h
 * @brief 주 시점 GPU 컬링 결과(배치마다 그린 인스턴스 수)를 몇 프레임 늦게 되읽어 배치 종류(굴절 · 왜곡)가 화면에 보였는지 붙잡고, 컬링 통계를 냅니다.
 * @details 간접 인자 버퍼의 앞 구간(컬링이 쓴 배치마다의 인자, gpu_cull.hlsl)을 기존 되읽기 고리(`AsyncBufferReadback`)로 읽는다. 기다리지 않는다.
 *          종류가 보인 마지막 프레임을 적고, 유지 프레임(`RenderSettings::_passVisibilityHoldFrames`)이 지나도록 안 보였으면 그 종류가 숨었다고 답한다(`updateHiddenMask`).
 *          되읽기는 2 ~ 3 프레임 늦어 다시 들어온 배치를 그 프레임에 모른다. 그래서 되읽기는 끄는 쪽만 정하고, 켜는 쪽은 그 프레임 CPU 절두체 판정이 정한다
 *          (`GPUScene::mayDrawInFrustum` — 숨은 종류라도 배치 하나가 절두체에 걸치면 켠다). 절두체 밖 배치는 GPU 컬링도 그리지 않으므로 뺀 패스가 그림을 바꾸는 프레임이 없다.
 *          절두체 안에서 가려진 배치는 빼지 않는다(가림이 풀린 첫 프레임을 CPU 가 모른다). 컷 · 순간 이동 · 처음 나타남도 같은 판정이 덮는다.
 *          Spartan 엔진의 바다 가시 되읽기(30 프레임 유지)와 같은 자리이고, 켜는 쪽을 CPU 로 당긴 것은 언리얼 `FPrimitiveSceneInfo` 의 CPU 절두체 컬링을 빌렸다.
 *          GPU 가 그 프레임에 실제로 그린 숨은 종류는 되읽기가 뒤늦게 세어 둔다(`getHiddenDrawnFrames` — 0 이 아니면 판정이 틀렸다).
 *          개발 도구가 빠진 수를 요청한 동안만(`requestCullReasons`) 그 프레임에 돈 모든 시점의 인자를 읽어 시점마다의 수도 낸다(`copyViewCullStats`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h"
#include "Engine/Rendering/Renderer/Diagnostics/FrameDebugDrawEvent.h"
#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;

    /**
     * @class PassVisibilityReadback
     * @brief 파일 머리말 참고. 요청 · 가져오기 · 판정은 렌더 스레드, 통계 읽기(`getCullStats`)는 어느 스레드든 된다.
     */
    REFLECT( DevReflect )
    class SW_API PassVisibilityReadback
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 그 프레임에 컬링이 돈 슬롯 하나와 그 슬롯의 시점입니다(`FramePassRecorder` 가 돌린 목록에서 적는다). */
        struct CullViewSlot
        {
            uint32             _cullSlot{ 0 };
            RenderCullViewType _type{ RenderCullViewType::SceneView };
            uint32             _index{ 0 };
        };
        /** @brief 요청 때의 값입니다. 굴절 · 왜곡 배치 번호는 `GPUScene::getScreenEffectBatches` 의 사본이다(값 구조체라 공개다 — 테스트가 `applyReadback` 의 인자로 만든다). */
        struct ReadbackMeta
        {
            vector<GPUScene::ScreenEffectBatch> _listBatch;
            vector<CullViewSlot>                _listView; ///< 빠진 수를 센 프레임에 돈 슬롯(세지 않으면 비었다)
            uint64                              _frameNumber{ 0 };
            uint32                              _candidateInstances{ 0 };
            uint32                              _batchCount{ 0 };
            uint32                              _statsArgumentIndex{ 0 }; ///< 슬롯 구간 안 통계 원소 번호(`GPUScene::getCullStatsArgumentIndex`)
            uint32                              _argsPerSlot{ 0 };        ///< 슬롯 구간의 원소 수(`GPUCullLayout`)
            uint8                               _hiddenMask{ 0 };         ///< 그 프레임에 뺀 종류(`updateHiddenMask` 가 낸 값)
        };

        PassVisibilityReadback()                                           = default;
        PassVisibilityReadback( const PassVisibilityReadback& )            = delete;
        PassVisibilityReadback& operator=( const PassVisibilityReadback& ) = delete;

        /** @brief 도착한 되읽기를 가져와 종류마다 보인 마지막 프레임과 통계를 고칩니다. 프레임 기록 앞에 부릅니다. */
        void poll();
        /**
         * @brief 주 시점 간접 인자의 배치 구간을 읽기 버퍼로 복사하는 명령을 넣습니다. 컬링과 그리기가 끝난 프레임 끝에 부릅니다.
         * @param bGPUCullingActive 이번 프레임에 컬링이 인자를 썼으면 true 입니다. 아니면 인자는 CPU 가 채운 전체 수라 읽지 않고 판정을 멈춘다(늘 보인다).
         * @param listView 빠진 수를 세는 프레임(`isCountingCullReasons`)에 돈 슬롯입니다. 비면 주 시점의 배치 구간만 읽는다.
         */
        void requestReadback( IRHIDevice& device, IRHICommandList& cmd, const GPUScene& gpuScene, bool bGPUCullingActive, uint64 frameNumber, vector<CullViewSlot> listView );
        /** @brief 읽기 고리를 놓고 판정을 처음으로 돌립니다. */
        void release();
        /**
         * @brief 이번 프레임 주 시점에서 뺄 배치 종류의 비트(비트 = `RenderPassVisibility`)입니다. 씬에 있고, 유지 프레임이 지나도록 되읽기에 안 보였고,
         *        이번 프레임 @p frustum(주 시점 컬링의 절두체)에 걸치는 배치가 없는 종류다.
         * @details 되읽기가 없으면(컬링 없음 · 아직 도착 전) 0 이다(모르면 빼지 않는다). 낸 비트는 이번 프레임의 되읽기 요청에 함께 적는다.
         */
        [[nodiscard]] uint8 updateHiddenMask( const GPUScene& gpuScene, const Frustum& frustum, uint64 frameNumber, uint32 holdFrames );
        /** @brief 마지막으로 되읽은 컬링 통계입니다. 어느 스레드에서 불러도 됩니다. */
        [[nodiscard]] RenderCullStats getCullStats() const;
        /** @brief 마지막으로 되읽은 시점마다의 컬링 수를 돈 차례로 복사합니다. 세지 않는 동안(`requestCullReasons` 가 끊김)은 비었습니다. 어느 스레드에서 불러도 됩니다. */
        void copyViewCullStats( vector<RenderViewCullStats>& outListView ) const;
        /** @brief 빠진 수를 절두체 밖 · 가림으로 나눠 세 달라고 합니다(렌더 디버거 · 감시 값이 읽을 때마다). 어느 스레드에서 불러도 되고, 마지막 요청 뒤 `kCullReasonHoldFrames` 동안 센다. */
        void requestCullReasons() const { _bCullReasonsRequested.store( 1 ); }
        /** @brief 이번 프레임 컬링이 시점마다 빠진 수를 세는지입니다(렌더 스레드 — `FramePassRecorder::fillCullParams`). */
        [[nodiscard]] bool isCountingCullReasons() const { return _cullReasonFramesLeft > 0; }
        /** @brief 되읽기가 숨었다고 했는데 절두체 판정으로 켠 프레임의 누적 수입니다(감시 값 `Render.VisibilityFrustumOverrides`). */
        const DevCounter& getFrustumOverrideFrames() const { return _frustumOverrideFrames; }
        /** @brief 뺀 종류의 배치를 GPU 가 그 프레임에 그린 프레임의 누적 수입니다(감시 값 `Render.VisibilityHiddenDrawnFrames`, 0 이어야 한다). */
        const DevCounter& getHiddenDrawnFrames() const { return _hiddenDrawnFrames; }
        /** @brief 두 누적 수를 0 으로 돌립니다(게임 인스턴스 경계 — `FrameRenderer::resetGameInstanceCounters`). */
        void resetCounters()
        {
            _frustumOverrideFrames.reset();
            _hiddenDrawnFrames.reset();
        }

    private:
        static constexpr uint32 kCullReasonHoldFrames = 60; ///< 요청이 끊긴 뒤에도 세는 프레임(읽는 쪽이 매 프레임 묻지 않아도 수가 끊기지 않는다)
        static constexpr uint32 kTypeCount            = static_cast<uint32>( RenderPassVisibility::Count );

        void publishStats( const RenderCullStats& stats );
        void publishViewStats( vector<RenderViewCullStats> listView );
        /** @brief 되읽은 바이트 @p bytes 를 그 요청 때 적은 값 @p meta 로 풀어 판정 · 통계를 고칩니다(`poll` 이 고리에서 받은 뒤 부른다). */
        FUNCTION( TestCallable )
        void applyReadback( const vector<uint8>& bytes, const ReadbackMeta& meta );

    private:
        AsyncBufferReadbackWithMeta<ReadbackMeta>              _readback{};
        vector<uint8>                                          _listScratchReadbackByte{};      ///< `poll` 이 프레임마다 받는 사본 바이트(용량이 남는다)
        uint64                                                 _arrLastSeenFrame[kTypeCount]{}; ///< 종류마다 주 시점에 보인 마지막 프레임
        uint64                                                 _hiddenMaskFrame{ 0 };           ///< `_hiddenMask` 를 낸 프레임(요청 프레임과 같을 때만 요청에 적는다)
        uint8                                                  _hiddenMask{ 0 };                ///< 마지막 `updateHiddenMask` 가 낸 값
        uint8                                                  _bHasResult{ SW_FALSE };         ///< 되읽은 결과가 하나라도 있다
        DevCounter                                             _frustumOverrideFrames{};
        DevCounter                                             _hiddenDrawnFrames{};
        SeqlockCell<RenderCullStats, SeqlockWriters::Multiple> _stats{ RenderCullStats{} }; ///< 마지막으로 되읽은 통계 한 벌(`getCullStats` 가 어느 스레드에서나 읽는다). 되읽기 전에 읽어도 빈 통계가 온다
        mutable atomic<uint8>                                  _bCullReasonsRequested{ 0 }; ///< 읽는 쪽이 세 달라고 넣는 우편함이라 const 로 읽는 쪽도 쓴다
        uint32                                                 _cullReasonFramesLeft{ 0 };  ///< 렌더 스레드만 — 0 이 아니면 세는 중
        mutable mutex                                          _viewStatsMutex;
        vector<RenderViewCullStats> _listViewStats             SW_GUARDED_BY( _viewStatsMutex ); ///< 마지막으로 되읽은 시점마다의 수(세지 않는 동안 비었다)
    };
} // namespace sw
