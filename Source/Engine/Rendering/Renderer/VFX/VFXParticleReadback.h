/**
 * @file VFXParticleReadback.h
 * @brief 물어본 재생의 살아 있는 입자를 몇 프레임 늦게 되읽는 고리(`VFXParticleReadback`)입니다. 자동화 감시 값 `VFX.ParticlesInBox` 가 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h"
#include "Engine/Rendering/VFX/GPUParticle.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class VFXGPUSimulation;

    /**
     * @class VFXParticleReadback
     * @brief 게임 스레드가 재생 토큰으로 물으면(`tryCopyParticles`) 그 재생이 끝날 때까지 프레임마다 렌더 입력(살아 있는 입자)을 되읽습니다. 물은 적이 없으면 버퍼도 복사도 없습니다.
     * @details 입자는 GPU 에만 있다. 게임 규칙은 입자를 읽지 않고, 시나리오가 "지붕 아래에 빗방울이 없다" 를 확인할 때만 쓴다. `FrameRenderState` 가 갖는다.
     */
    class SW_API VFXParticleReadback
    {
    public:
        /** @brief 한 프레임에 되읽는 재생의 상한입니다. */
        static constexpr uint32 kMaxEmitters = 8;
        /** @brief 한 프레임에 되읽는 입자 풀 크기의 합의 상한입니다. 넘는 재생은 오류를 남기고 되읽지 않는다. */
        static constexpr uint32 kMaxParticles = 8192;

        VFXParticleReadback();
        ~VFXParticleReadback();
        VFXParticleReadback( const VFXParticleReadback& )            = delete;
        VFXParticleReadback& operator=( const VFXParticleReadback& ) = delete;

        /**
         * @brief 재생 @p pRunToken 의 마지막 사본(시뮬레이션 공간)을 @p outListParticle 에 줍니다. 처음 물으면 되읽기를 시작하고, 사본이 아직 없으면 false 입니다. 게임 스레드에서 부릅니다.
         */
        [[nodiscard]] bool tryCopyParticles( const shared_ptr<const VFXGPURunToken>& pRunToken, vector<GPUParticle>& outListParticle ) const;

        /** @brief 지켜보는 재생의 살아 있는 수와 입자를 모으는 복사를 넣고 되읽기를 요청합니다. 렌더 패스 밖, 그리기가 끝난 뒤 렌더 스레드에서 부릅니다. */
        void requestReadback( IRHIDevice& device, IRHICommandList& cmd, const VFXGPUSimulation& simulation );
        /** @brief 도착한 가장 최근 사본을 재생마다 나눠 둡니다. 프레임 앞에서 렌더 스레드가 부릅니다. */
        void poll();
        /** @brief 버퍼와 고리를 놓습니다. 여러 번 불러도 됩니다. */
        void release( IRHIDevice* pDevice );

    private:
        /** @brief 지켜보는 재생 하나입니다. */
        struct WatchedRun
        {
            weak_ptr<const VFXGPURunToken> _pRunToken; ///< 빌리지 않고 지켜본다 — 쥐면 렌더 스레드가 끝난 재생의 GPU 상태를 놓지 못한다
            vector<GPUParticle>            _listParticle{};
            uint64                         _watchID{ 0 }; ///< 사본을 이 재생에 잇는 번호(토큰 주소는 다시 쓰일 수 있다)
            uint8                          _bHasSample{ SW_FALSE };
        };

        /** @brief 요청 하나에서 재생 하나의 자리입니다. */
        struct ReadbackEntry
        {
            uint64 _watchID{ 0 };
            uint32 _firstParticle{ 0 };
            uint32 _particleCount{ 0 }; ///< 풀 크기 — 살아 있는 수는 사본의 머리 단어에 있다
        };

        struct ReadbackMeta
        {
            uint32                             _emitterCount{ 0 };
            array<ReadbackEntry, kMaxEmitters> _arrEntry{};
        };

    private:
        mutable mutex                             _mutex;
        mutable vector<WatchedRun> _listWatched   SW_GUARDED_BY( _mutex );
        mutable uint64 _nextWatchID               SW_GUARDED_BY( _mutex );
        RHIStructuredBuffer                       _probeBuffer; ///< 재생마다 살아 있는 수 한 단어(`kMaxEmitters`), 이어서 입자
        AsyncBufferReadbackWithMeta<ReadbackMeta> _readback;
        vector<uint8>                             _listPollBytes; ///< `poll` 이 받는 사본(프레임마다 재사용)
        vector<RHIBufferTransition>               _listBefore;    ///< `requestReadback` 의 복사 앞 전환(프레임마다 재사용)
        vector<RHIBufferTransition>               _listAfter;     ///< 복사 뒤 전환
    };
} // namespace sw
