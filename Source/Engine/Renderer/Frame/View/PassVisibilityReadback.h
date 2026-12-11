/**
 * @file PassVisibilityReadback.h
 * @brief 주 시점 GPU 컬링 결과(배치마다 그린 인스턴스 수)를 몇 프레임 늦게 되읽어 배치 종류(굴절 · 왜곡)가 화면에 보였는지 붙잡고, 컬링 통계를 냅니다.
 * @details 간접 인자 버퍼의 앞 구간(컬링이 쓴 배치마다의 인자, gpu_cull.hlsl)을 기존 되읽기 고리(`AsyncBufferReadback`)로 읽는다. 기다리지 않는다.
 *          종류가 보인 마지막 프레임을 적고, 유지 프레임(`RenderSettings::_passVisibilityHoldFrames`)이 지나도록 안 보였으면 그 종류가 숨었다고 답한다(`computeHiddenMask`).
 *          되읽기는 2 ~ 3 프레임 늦어 다시 들어온 배치를 그 프레임에 모른다. 그래서 되읽기는 끄는 쪽만 정하고, 켜는 쪽은 그 프레임 CPU 절두체 판정이 정한다
 *          (`GPUScene::mayDrawInFrustum` — 숨은 종류라도 배치 하나가 절두체에 걸치면 켠다). 절두체 밖 배치는 GPU 컬링도 그리지 않으므로 뺀 패스가 그림을 바꾸는 프레임이 없다.
 *          절두체 안에서 가려진 배치는 빼지 않는다(가림이 풀린 첫 프레임을 CPU 가 모른다). 컷 · 순간 이동 · 처음 나타남도 같은 판정이 덮는다.
 *          Spartan 엔진의 바다 가시 되읽기(30 프레임 유지)와 같은 자리이고, 켜는 쪽을 CPU 로 당긴 것은 언리얼 `FPrimitiveSceneInfo` 의 CPU 절두체 컬링을 빌렸다.
 *          GPU 가 그 프레임에 실제로 그린 숨은 종류는 되읽기가 뒤늦게 세어 둔다(`getHiddenDrawnFrames` — 0 이 아니면 판정이 틀렸다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/AsyncBufferReadback.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Scene/GPUScene.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;

    /**
     * @class PassVisibilityReadback
     * @brief 파일 머리말 참고. 요청 · 가져오기 · 판정은 렌더 스레드, 통계 읽기(`getCullStats`)는 어느 스레드든 된다.
     */
    class SW_API PassVisibilityReadback
    {
    public:
        /** @brief 주 시점 컬링 통계입니다(되읽은 프레임의 값). 렌더 디버거가 띄운다. */
        struct CullStats
        {
            uint32 _visibleInstances{ 0 };   ///< 컬링을 지나 그린 인스턴스 수(배치 인자의 인스턴스 수 합)
            uint32 _candidateInstances{ 0 }; ///< 컬링에 들어간 인스턴스 수(배치 인스턴스 구간의 합)
            uint32 _batchCount{ 0 };
            uint32 _frustumCulled{ 0 };            ///< 절두체 밖이라 빠진 인스턴스 수(`_bCullReasonsValid` 일 때만)
            uint32 _occluded{ 0 };                 ///< 가려서 빠진 인스턴스 수(2 단계 가림은 뒤 단계의 마지막 판정)
            uint8  _bValid{ SW_FALSE };            ///< 되읽은 값이 있다(컬링이 없는 백엔드 · 첫 프레임들은 없다)
            uint8  _bCullReasonsValid{ SW_FALSE }; ///< 나눈 수가 있다(`requestCullReasons` 뒤 몇 프레임). LOD 크로스페이드 · GPU 메시 입자 빈 칸 · 패스 · 레이어로 뺀 칸이 없으면 둘의 합이 후보 - 그린 수다
        };

        PassVisibilityReadback();
        PassVisibilityReadback( const PassVisibilityReadback& )            = delete;
        PassVisibilityReadback& operator=( const PassVisibilityReadback& ) = delete;

        /** @brief 도착한 되읽기를 가져와 종류마다 보인 마지막 프레임과 통계를 고칩니다. 프레임 기록 앞에 부릅니다. */
        void poll();
        /**
         * @brief 주 시점 간접 인자의 배치 구간을 읽기 버퍼로 복사하는 명령을 넣습니다. 컬링과 그리기가 끝난 프레임 끝에 부릅니다.
         * @param bGPUCullingActive 이번 프레임에 컬링이 인자를 썼으면 true 입니다. 아니면 인자는 CPU 가 채운 전체 수라 읽지 않고 판정을 멈춘다(늘 보인다).
         */
        void requestReadback( IRHIDevice& device, IRHICommandList& cmd, const GPUScene& gpuScene, bool bGPUCullingActive, uint64 frameNumber );
        /** @brief 읽기 고리를 놓고 판정을 처음으로 돌립니다. */
        void release();
        /**
         * @brief 이번 프레임 주 시점에서 뺄 배치 종류의 비트(비트 = `RenderPassVisibility`)입니다. 씬에 있고, 유지 프레임이 지나도록 되읽기에 안 보였고,
         *        이번 프레임 @p frustum(주 시점 컬링의 절두체)에 걸치는 배치가 없는 종류다.
         * @details 되읽기가 없으면(컬링 없음 · 아직 도착 전) 0 이다(모르면 빼지 않는다). 낸 비트는 이번 프레임의 되읽기 요청에 함께 적는다.
         */
        [[nodiscard]] uint8 computeHiddenMask( const GPUScene& gpuScene, const Frustum& frustum, uint64 frameNumber, uint32 holdFrames );
        /** @brief 마지막으로 되읽은 컬링 통계입니다. 어느 스레드에서 불러도 됩니다. */
        [[nodiscard]] CullStats getCullStats() const;
        /** @brief 빠진 수를 절두체 밖 · 가림으로 나눠 세 달라고 합니다(렌더 디버거 · 감시 값이 읽을 때마다). 어느 스레드에서 불러도 되고, 마지막 요청 뒤 `kCullReasonHoldFrames` 동안 센다. */
        void requestCullReasons() { _bCullReasonsRequested.store( 1 ); }
        /** @brief 이번 프레임 주 시점 컬링이 빠진 수를 세는지입니다(렌더 스레드 — `FramePassRecorder::fillCullParams`). */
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
        /** @brief 요청 때의 값입니다(요청 번호 % 개수 로 찾고 `_serial` 로 맞춰 본다). 굴절 · 왜곡 배치 번호는 `GPUScene::getScreenEffectBatches` 의 사본이다. */
        struct ReadbackMeta
        {
            uint64                              _serial{ 0 }; ///< 이 칸을 채운 요청 번호
            vector<GPUScene::ScreenEffectBatch> _listBatch;
            uint64                              _frameNumber{ 0 };
            uint32                              _candidateInstances{ 0 };
            uint32                              _batchCount{ 0 };
            uint32                              _statsArgumentIndex{ 0 };  ///< 통계 원소 번호(`GPUScene::getCullStatsArgumentIndex`)
            uint8                               _hiddenMask{ 0 };          ///< 그 프레임에 뺀 종류(`computeHiddenMask` 가 낸 값)
            uint8                               _bCullReasons{ SW_FALSE }; ///< 그 프레임 컬링이 빠진 수를 셌다
        };
        static constexpr uint32 kReadbackMetaCount    = 8;
        static constexpr uint32 kCullReasonHoldFrames = 60; ///< 요청이 끊긴 뒤에도 세는 프레임(읽는 쪽이 매 프레임 묻지 않아도 수가 끊기지 않는다)
        static constexpr uint32 kKindCount            = static_cast<uint32>( RenderPassVisibility::Count );

        void publishStats( const CullStats& stats );
        /** @brief 요청 @p serial 때 적은 값입니다. 그 칸을 다른 요청이 덮었으면 nullptr 입니다. */
        const ReadbackMeta* findMeta( uint64 serial ) const;
        /** @brief 요청 @p serial 의 되읽은 바이트 @p bytes 를 그 요청 때 적은 값으로 풀어 판정 · 통계를 고칩니다(`poll` 이 고리에서 받은 뒤 부른다). */
        void applyReadback( const vector<uint8>& bytes, uint64 serial );

        friend struct PassVisibilityReadbackTestAccess; ///< 테스트가 칸을 채우고 장치 없이 `applyReadback` 을 부른다

    private:
        AsyncBufferReadback                              _readback{};
        ReadbackMeta                                     _arrMeta[kReadbackMetaCount]{};
        uint64                                           _readbackSerial{ 0 };
        uint64                                           _arrLastSeenFrame[kKindCount]{}; ///< 종류마다 주 시점에 보인 마지막 프레임
        uint64                                           _hiddenMaskFrame{ 0 };           ///< `_hiddenMask` 를 낸 프레임(요청 프레임과 같을 때만 요청에 적는다)
        uint8                                            _hiddenMask{ 0 };                ///< 마지막 `computeHiddenMask` 가 낸 값
        uint8                                            _bHasResult{ SW_FALSE };         ///< 되읽은 결과가 하나라도 있다
        DevCounter                                       _frustumOverrideFrames{};
        DevCounter                                       _hiddenDrawnFrames{};
        SeqlockCell<CullStats, SeqlockWriters::Multiple> _stats; ///< 마지막으로 되읽은 통계 한 벌(`getCullStats` 가 어느 스레드에서나 읽는다)
        atomic<uint8>                                    _bCullReasonsRequested{ 0 };
        uint32                                           _cullReasonFramesLeft{ 0 }; ///< 렌더 스레드만 — 0 이 아니면 세는 중
    };
} // namespace sw
