#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Log/ScopedDeferredLog.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 완료 통지와 소비자가 함께 쥐는 상태입니다. 통지가 `shutdown` 뒤에도 도착하므로 고리와 수명을 따로 두고 `shared_ptr` 로 쥔다.
     */
    struct AsyncBufferReadback::State
    {
        /** @brief 읽기 버퍼 칸의 상태입니다. */
        ENUM()
        enum class SlotState : uint8
        {
            Free,     ///< 다음 요청이 쓸 수 있다
            InFlight, ///< 요청했고 통지가 아직 안 왔다
            Blocked,  ///< 통지가 `Abandoned` 였거나 읽지 못했다 — GPU 복사 · 매핑이 아직 걸려 있을 수 있어, 뒤 요청의 `Completed` 가 올 때까지 쓰지 않는다
        };

        mutex                  _mutex;
        uint8 _bHasLatest      SW_GUARDED_BY( _mutex ){ SW_FALSE };
        uint8 _bFresh          SW_GUARDED_BY( _mutex ){ SW_FALSE }; ///< `_latest` 를 아직 아무도 가져가지 않았다
        uint8 _bSignalPending  SW_GUARDED_BY( _mutex ){ SW_FALSE }; ///< 칸이 모두 `Blocked` 라 복사 없는 완료 통지를 걸어 두었다
        IRHIDevice* _pDevice   SW_GUARDED_BY( _mutex );             ///< `shutdown` 이 null 로 만든다 — 그 뒤의 콜백은 읽지 않는다
        RHIBufferHandle        _arrBuffer[kSlotCount] SW_GUARDED_BY( _mutex ){};
        uint64                 _arrTag[kSlotCount] SW_GUARDED_BY( _mutex ){};
        const uint32           _sizeBytes;
        SlotState              _arrSlotState[kSlotCount] SW_GUARDED_BY( _mutex ){}; ///< 칸마다 `SlotState`(0 = Free)
        vector<uint8> _latest  SW_GUARDED_BY( _mutex ){};                           ///< 가장 최근에 도착한 내용
        vector<uint8> _scratch SW_GUARDED_BY( _mutex ){};                           ///< 읽는 그릇 — 성공하면 `_latest` 와 맞바꾼다
        uint64 _latestTag      SW_GUARDED_BY( _mutex ){ 0 };
        /** @brief 만든 버퍼로 상태를 세웁니다 — 크기는 이 뒤로 바뀌지 않고(const), 장치 · 버퍼는 `shutdown` 이 잠금 아래에서 비운다. */
        State( IRHIDevice* pDevice, uint32 sizeBytes, const RHIBufferHandle ( &arrBuffer )[kSlotCount] )
            : _mutex{}
            , _pDevice{ pDevice }
            , _sizeBytes{ sizeBytes }
        {
            for ( uint32 slot = 0; slot < kSlotCount; ++slot )
            {
                _arrBuffer[slot] = arrBuffer[slot];
            }
        }

        /**
         * @brief 요청 하나의 GPU 완료 통지를 받습니다. `Completed` 면 읽어 오고 칸을 비웁니다.
         * @details 칸은 읽은 뒤에만 비운다. 먼저 비우면 못 기다린 비우기나 읽기 실패에서 매핑이 걸린 버퍼가 다음 복사의 목적지가 된다.
         *          `Completed` 는 그 프레임 앞의 GPU 일이 모두 끝났다는 뜻이라(큐 순서) 앞서 격리한 칸도 함께 푼다.
         */
        void onGPUCompletion( uint32 slot, RHIFrameCompletion result )
        {
            const ScopedDeferredLog deferredLog;
            scoped_lock<mutex>      lock{ _mutex };
            if ( result != RHIFrameCompletion::Completed )
            {
                _arrSlotState[slot] = SlotState::Blocked;
                return;
            }
            releaseBlocked();
            if ( _pDevice == nullptr )
            {
                _arrSlotState[slot] = SlotState::Free;
                return;
            }
            _scratch.resize( _sizeBytes ); // 같은 크기면 할당 · 채우기 없음 — 완료마다 새 벡터를 만들던 것(맞바꾼 옛 `_latest` 가 다음 읽기의 그릇이 된다)
            if ( _pDevice->readReadbackBuffer( _arrBuffer[slot], _sizeBytes, _scratch.data() ) == false )
            {
                _arrSlotState[slot] = SlotState::Blocked;
                // 장치를 잃었으면 `RHI.DeviceLost` 가 이미 알렸다. 손실 직전 프레임의 `Completed` 가 손실 뒤에 와서 읽기가 지는 것은 그 결과라 다시 경고하지 않는다.
                if ( _pDevice->isDeviceLost() )
                    return;
                SW_LOG_WARNING_ID( "AsyncBufferReadback.FailedReadBackSlot", "Failed to read back slot %# (tag %#); the previous value stays", slot, _arrTag[slot] );
                return;
            }
            _arrSlotState[slot] = SlotState::Free;
            // 통지 순서는 요청 순서와 같지만, 더 새 내용이 이미 도착해 있으면 덮지 않는다.
            if ( _bHasLatest != SW_FALSE && _arrTag[slot] < _latestTag )
                return;
            _latest.swap( _scratch );
            _latestTag  = _arrTag[slot];
            _bHasLatest = SW_TRUE;
            _bFresh     = SW_TRUE;
        }

        /** @brief 복사 없이 건 완료 통지입니다. `Completed` 면 그 앞의 GPU 일이 모두 끝났으니(큐 순서) 격리한 칸을 풉니다. */
        void onSignalCompletion( RHIFrameCompletion result )
        {
            scoped_lock<mutex> lock{ _mutex };
            _bSignalPending = SW_FALSE;
            if ( result == RHIFrameCompletion::Completed )
                releaseBlocked();
        }

        void releaseBlocked() SW_REQUIRES_LOCK( _mutex )
        {
            for ( SlotState& rState : _arrSlotState )
            {
                if ( rState == SlotState::Blocked )
                    rState = SlotState::Free;
            }
        }
    };

    AsyncBufferReadback::AsyncBufferReadback()  = default;
    AsyncBufferReadback::~AsyncBufferReadback() = default;

    bool AsyncBufferReadback::initialize( IRHIDevice* pDevice, uint32 elementSize, uint32 elementCount )
    {
        shutdown();
        const bool bInvalid = pDevice == nullptr || elementSize == 0 || elementCount == 0;
        if ( bInvalid )
            return false;
        RHIBufferDesc readbackDesc{};
        readbackDesc._type         = RHIBufferType::Readback;
        readbackDesc._elementSize  = elementSize;
        readbackDesc._elementCount = elementCount;
        RHIBufferHandle arrBuffer[kSlotCount]{};
        for ( uint32 slot = 0; slot < kSlotCount; ++slot )
        {
            arrBuffer[slot] = pDevice->createBuffer( RHIResourceCreateKey{}, readbackDesc );
            if ( arrBuffer[slot] != nullptr )
                continue;
            SW_LOG_ERROR_ID( "AsyncBufferReadback.FailedCreateReadbackBuffer", "Failed to create readback buffer %# (%# x %# bytes)", slot, elementSize, elementCount );
            for ( uint32 made = 0; made < slot; ++made )
            {
                pDevice->releaseHandle( arrBuffer[made] );
            }
            return false;
        }
        _pState       = make_shared<State>( pDevice, elementSize * elementCount, arrBuffer );
        _elementCount = elementCount;
        return true;
    }

    void AsyncBufferReadback::shutdown()
    {
        if ( _pState == nullptr )
            return;
        // 잠금 안에서는 장치 · 버퍼를 꺼내 비우고, 장치 호출(버퍼 지우기)은 잠금 밖에서 한다(잠금은 잎 잠금, 결정 5-3).
        IRHIDevice*     pDevice = nullptr;
        RHIBufferHandle arrBuffer[kSlotCount]{};
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            pDevice           = _pState->_pDevice;
            _pState->_pDevice = nullptr; // 이미 등록된 콜백은 도착해도 읽지 않는다
            for ( uint32 slot = 0; slot < kSlotCount; ++slot )
            {
                arrBuffer[slot]           = _pState->_arrBuffer[slot];
                _pState->_arrBuffer[slot] = nullptr;
            }
        }
        for ( const RHIBufferHandle buffer : arrBuffer )
        {
            if ( buffer != nullptr && pDevice != nullptr )
                pDevice->releaseHandle( buffer ); // 백엔드가 GPU 가 쓰는 동안은 지우지 않는다(지연 해제)
        }
        _pState.reset();
        _elementCount = 0;
    }

    bool AsyncBufferReadback::request( IRHICommandList& commands, RHIBufferHandle source, RHIBufferState stateAfter, uint64 tag )
    {
        if ( _pState == nullptr || source == nullptr )
            return false;
        IRHIDevice*       pDevice = nullptr;
        uint32            slot    = kSlotCount;
        RHIBufferHandle   target  = nullptr;
        shared_ptr<State> pState  = _pState;
        {
            scoped_lock<mutex> lock{ _pState->_mutex };
            pDevice           = _pState->_pDevice;
            bool bAnyInFlight = false;
            for ( uint32 index = 0; index < kSlotCount; ++index )
            {
                const State::SlotState state = _pState->_arrSlotState[index];
                if ( state == State::SlotState::Free && slot == kSlotCount )
                    slot = index;
                bAnyInFlight = bAnyInFlight || state == State::SlotState::InFlight;
            }
            if ( pDevice == nullptr )
                return false;
            if ( slot == kSlotCount )
            {
                // 칸이 모두 격리면 이 칸들을 풀 `Completed` 가 올 요청이 없다. 복사 없는 통지 하나로 이 프레임의 완료를 받아 푼다.
                if ( bAnyInFlight == false && _pState->_bSignalPending == SW_FALSE )
                {
                    _pState->_bSignalPending = SW_TRUE;
                    auto onProbe             = [pState]( RHIFrameCompletion result )
                    { pState->onSignalCompletion( result ); };
                    pDevice->enqueueFrameCompletion( SW_DELEGATE_LAMBDA( RHIFrameCompletionDelegate, onProbe ) );
                }
                return false;
            }
            _pState->_arrSlotState[slot] = State::SlotState::InFlight;
            _pState->_arrTag[slot]       = tag;
            target                       = _pState->_arrBuffer[slot];
        }
        commands.transitionBuffer( source, RHIBufferState::CopySource );
        commands.copyBufferToReadback( source, target, _pState->_sizeBytes );
        commands.transitionBuffer( source, stateAfter );
        // 이 프레임의 GPU 작업이 끝난 뒤에 `Completed` 로 불린다 — 그때 읽어도 기다리지 않는다. 못 기다린 비우기는 `Abandoned` 다.
        auto onDone = [pState, slot]( RHIFrameCompletion result )
        { pState->onGPUCompletion( slot, result ); };
        pDevice->enqueueFrameCompletion( SW_DELEGATE_LAMBDA( RHIFrameCompletionDelegate, onDone ) );
        return true;
    }

    bool AsyncBufferReadback::takeLatest( vector<uint8>& outBytes, uint64& outTag )
    {
        if ( _pState == nullptr )
            return false;
        scoped_lock<mutex> lock{ _pState->_mutex };
        if ( _pState->_bFresh == SW_FALSE )
            return false;
        // 맞바꾼다 — 프레임마다 도는 소비자(HZB · 패스 가시성 · VFX)가 쥔 그릇이 `_latest` 가 되고, 복사 없이 그 그릇이 다음 읽기의 `_scratch` 로 돌아온다.
        // 가져간 뒤 `_latest` 는 `_bFresh` 가 거짓이라 아무도 읽지 않는다(내용은 옛 값이어도 된다).
        outBytes.swap( _pState->_latest );
        outTag           = _pState->_latestTag;
        _pState->_bFresh = SW_FALSE;
        return true;
    }
} // namespace sw

#include "AsyncBufferReadback.cpp.gen.inl"
