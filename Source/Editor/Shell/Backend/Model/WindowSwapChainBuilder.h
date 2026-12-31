/**
 * @file WindowSwapChainBuilder.h
 * @brief 에디터 보조 창의 스왑체인을 UI 스레드가 아닌 곳에서 짓고, 다 지은 것을 UI 스레드가 가져가게 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/DedicatedWorker.h"

#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/RHISwapChainDesc.h"

namespace sw
{
    class IRHIDevice;
    class RenderThread;
} // namespace sw

namespace sw::editor
{
    /**
     * @class WindowSwapChainBuild
     * @brief 짓는 중이거나 다 지었지만 아직 가져가지 않은 창 스왑체인 하나입니다. UI 스레드만 만집니다.
     */
    class WindowSwapChainBuild
    {
    public:
        /** @brief 짓기가 끝났으면(실패 포함) true 입니다. */
        [[nodiscard]] bool isFinished() const { return _pResult->getState() != AsyncLoadState::Pending; }
        /**
         * @brief 다 지을 때까지 기다려 장치의 목록에 든 스왑체인을 꺼냅니다. 한 번만 부릅니다. 짓지 못했으면 nullptr 입니다(이유는 장치가 남겼다).
         * @details 기다리는 동안 이 스레드의 창에 온 보낸 메시지를 처리한다(드라이버가 그 응답을 기다릴 수 있다). 끝난 것을 꺼내면 기다리지 않는다.
         */
        [[nodiscard]] IRHISwapChain* take();

    private:
        friend class WindowSwapChainBuilder;

        /** @brief 지은 것입니다. 전용 스레드가 지으면 장치에 넘기기 전의 소유(`_pBuilt`), 렌더 스레드가 지으면 이미 장치에 든 포인터(`_pAttached`)다. */
        struct Built
        {
            unique_ptr<IRHISwapChain> _pBuilt{};
            IRHISwapChain*            _pAttached{ nullptr };
        };
        using Result = AsyncLoadResult<Built>;

        /** @brief 이 스레드(렌더 스레드, 또는 그 명령을 잃었을 때의 UI 스레드)에서 장치에 바로 만듭니다. 이미 끝났으면 아무것도 하지 않습니다. */
        static void createOnDevice( IRHIDevice& device, const RHISwapChainDesc& desc, Result& result );

        uint32             _windowID{ 0 };
        IRHIDevice*        _pDevice{ nullptr };
        RenderThread*      _pRenderThread{ nullptr }; ///< 렌더 스레드가 지으면 그 스레드(전용 스레드가 지으면 nullptr)
        RHISwapChainDesc   _desc{};
        shared_ptr<Result> _pResult{};
    };

    /**
     * @class WindowSwapChainBuilder
     * @brief 창 번호(ImGui 뷰포트 ID)마다 짓는 중인 스왑체인 하나를 듭니다. 모든 함수는 UI 스레드가 부르고 어느 것도 기다리지 않습니다(`finish` 만 기다린다).
     * @details OS 가 스왑체인을 만드는 데 DX12 실측 54 ms 가 걸려, UI 스레드가 만들면 패널을 새 창으로 띄운 프레임이 그만큼 멈췄다. 짓는 동안 그 창은 비어 있다. 짓는 곳은 둘이다.
     *          - 전용 스레드: 다른 스레드에서 지을 수 있는 장치(`RHICapabilities::_bThreadSafeSwapChainCreation` — DX12 · Vulkan). 렌더 스레드도 세우지 않는다.
     *            작업 풀이 아닌 까닭은 드라이버가 그 창에 보낸 메시지를 UI 스레드가 처리해야 짓기가 끝날 수 있는데, 풀의 일은 기다리는 UI · 렌더 스레드가 가져가 돌 수 있어서다.
     *          - 렌더 스레드의 명령: 나머지(DX11 · OpenGL · WebGPU). DX11 은 즉시 컨텍스트와 DXGI 호출이 겹치면 안 되고, GL 은 문맥을 쥔 스레드만 창 표면을 건다.
     *            언리얼이 `RHICreateViewport` 를 렌더 스레드에 넘기는 자리와 같다(기억에 의존한 비교).
     *            https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-render-multi-thread-intro
     *            그동안 렌더 스레드의 프레임이 길어지므로, 패킷 링이 차면 게임 스레드가 제출에서 기다린다.
     */
    class WindowSwapChainBuilder
    {
    public:
        WindowSwapChainBuilder() = default;
        /** @brief 전용 스레드를 멈춥니다. 짓는 중인 창은 그 앞에 `finish` · `release` 로 모두 거둔다(창과 장치가 스왑체인보다 오래 산다). */
        ~WindowSwapChainBuilder() { stop(); }

        WindowSwapChainBuilder( const WindowSwapChainBuilder& )            = delete;
        WindowSwapChainBuilder& operator=( const WindowSwapChainBuilder& ) = delete;

        /** @brief 창 @p windowID 의 스왑체인을 @p desc 로 짓기 시작합니다. 장치가 렌더 스레드에서만 만들 수 있고 @p pRenderThread 가 없거나 붙어 있지 않으면 이 자리에서 만듭니다. */
        void request( IRHIDevice& device, RenderThread* pRenderThread, uint32 windowID, const RHISwapChainDesc& desc );
        /** @brief 창 @p windowID 의 스왑체인을 짓는 중이거나 아직 가져가지 않았으면 true 입니다. */
        [[nodiscard]] bool isPending( uint32 windowID ) const;
        /**
         * @brief 다 지은 창 하나를 장치에 넘기고 꺼냅니다. 다 지은 것이 없으면 기다리지 않고 false 입니다.
         * @param pOutSwapChain 지은 스왑체인입니다. 짓지 못한 창이면 nullptr 입니다(이유는 장치가 남겼다).
         */
        [[nodiscard]] bool tryTakeBuilt( uint32& outWindowID, IRHISwapChain*& pOutSwapChain );
        /** @brief 짓는 중인 창 @p windowID 를 다 지을 때까지 기다려 꺼냅니다. 짓지 못했으면 nullptr 입니다. 결정적 실행만 부릅니다. */
        [[nodiscard]] IRHISwapChain* finish( uint32 windowID );
        /** @brief 짓는 중인 창 @p windowID 를 목록에서 빼 넘깁니다. 닫는 창은 다 지은 뒤에 부순다(`WindowSwapChainCloser`). 짓는 중이 아니면 빈 값입니다. */
        [[nodiscard]] optional<WindowSwapChainBuild> release( uint32 windowID );
        /** @brief 전용 스레드를 멈춥니다. 짓는 중인 창이 없어야 합니다. 다시 `request` 하면 새로 띄웁니다. */
        void stop();

    private:
        /** @brief 전용 스레드가 받는 일 하나입니다. */
        struct Job
        {
            IRHIDevice*                              _pDevice{ nullptr };
            RHISwapChainDesc                         _desc{};
            shared_ptr<WindowSwapChainBuild::Result> _pResult{};
        };

        /** @brief 전용 스레드의 본문입니다. */
        void buildOnWorker( Job& job, bool bStopping );
        /** @brief 다 지은(또는 다 지을) @p index 번째 창을 목록에서 뺍니다. */
        WindowSwapChainBuild removeAt( size_t index );

    private:
        vector<WindowSwapChainBuild> _listPending;
        DedicatedWorker<Job>         _worker;
    };
} // namespace sw::editor
