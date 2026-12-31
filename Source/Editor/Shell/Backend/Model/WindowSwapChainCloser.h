/**
 * @file WindowSwapChainCloser.h
 * @brief 닫은 에디터 보조 창의 스왑체인과 OS 창을, UI 스레드가 렌더 스레드도 GPU 도 기다리지 않고 차례대로 부숩니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Editor/Shell/Backend/Model/WindowSwapChainBuilder.h"

namespace sw
{
    class IRHIDevice;
    class IRHISwapChain;
    class RenderThread;
} // namespace sw

namespace sw::editor
{
    class EditorDrawReleaseQueue;

    /**
     * @class WindowSwapChainCloser
     * @brief 닫는 중인 창의 목록입니다. 모든 함수는 UI 스레드가 부르고 `finish` 말고는 기다리지 않습니다.
     * @details 창 하나는 이 차례로 사라진다. 앞 단계가 끝난 것을 UI 스레드가 프레임마다(`update`) 보고 다음 단계를 낸다.
     *          1. 짓는 중이던 스왑체인이면 다 지을 때까지 둔다(짓는 스레드가 그 창을 쓴다).
     *          2. 이미 낸 스냅샷이 그 스왑체인에 그리므로, 그것을 그린 마지막 프레임의 GPU 작업이 끝나기를 기다린다(`EditorDrawReleaseQueue`).
     *          3. 렌더 스레드가 스왑체인을 부순다(`RenderThread::enqueueCommand` — 프레임 사이라 기록과 겹치지 않는다).
     *          4. UI 스레드가 OS 창을 부순다. 창은 스왑체인보다 늦게 사라져야 하고, 만든 스레드만 부술 수 있다.
     *             https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-destroywindow ("A thread cannot use DestroyWindow to destroy a window created by a different thread.")
     *          그동안 창을 숨겨 두는 일은 부르는 쪽이 한다.
     */
    class WindowSwapChainCloser
    {
    public:
        /** @brief OS 창을 부숩니다. 스왑체인이 사라진 뒤 UI 스레드에서 한 번 불린다. */
        using DestroyWindowDelegate = Delegate<void()>;

        WindowSwapChainCloser() = default;
        /** @brief 닫는 중인 창이 없어야 합니다(`finish`). */
        ~WindowSwapChainCloser() { SW_ASSERT( _listClosing.empty() ); }

        WindowSwapChainCloser( const WindowSwapChainCloser& )            = delete;
        WindowSwapChainCloser& operator=( const WindowSwapChainCloser& ) = delete;

        /** @brief 그려 왔을 수 있는 스왑체인 @p swapChain 의 창을 닫기 시작합니다. 이 뒤에 내는 스냅샷은 그 스왑체인을 그리지 않아야 합니다. */
        void close( IRHIDevice& device, RenderThread* pRenderThread, EditorDrawReleaseQueue& drawReleaseQueue, IRHISwapChain& swapChain, DestroyWindowDelegate destroyWindow );
        /** @brief 스왑체인을 아직 짓는 중인 창을 닫기 시작합니다(`WindowSwapChainBuilder::release` 가 준 것). 그려진 적이 없어 다 짓는 대로 부순다. */
        void close( IRHIDevice& device, RenderThread* pRenderThread, WindowSwapChainBuild build, DestroyWindowDelegate destroyWindow );
        /** @brief 앞 단계가 끝난 창마다 다음 단계를 냅니다. 프레임마다 한 번 부릅니다. */
        void update();
        /** @brief 닫는 중인 창을 모두 끝까지 부숩니다. 낸 스냅샷이 다 그려진 뒤, 에디터 렌더러를 내릴 때만 부릅니다. 돌아오면 이 목록이 맡긴 렌더 명령도 남지 않는다. */
        void finish();
        /** @brief 닫는 중인 창 수입니다. */
        [[nodiscard]] size_t getClosingCount() const { return _listClosing.size(); }

    private:
        /** @brief 다른 스레드가 올리는 단계입니다. 늦게 도는 해제 콜백 · 명령이 창보다 오래 살 수 있어 나눠 든다. */
        struct Progress
        {
            atomic<bool> _bDrawn{ false };     ///< 이 스왑체인에 그린 마지막 프레임이 GPU 에서 끝났다
            atomic<bool> _bDestroyed{ false }; ///< 스왑체인이 사라졌다
        };
        /** @brief 닫는 중인 창 하나입니다. */
        struct ClosingWindow
        {
            IRHIDevice*                    _pDevice{ nullptr };
            RenderThread*                  _pRenderThread{ nullptr };
            IRHISwapChain*                 _pSwapChain{ nullptr }; ///< 짓는 중이거나 짓지 못했으면 nullptr
            optional<WindowSwapChainBuild> _build{};               ///< 아직 짓는 중인 스왑체인
            shared_ptr<Progress>           _pProgress{};
            DestroyWindowDelegate          _destroyWindow{};
            bool                           _bDestroyRequested{ false }; ///< 스왑체인 부수기를 맡겼다
            bool                           _bWindowDestroyed{ false };  ///< OS 창까지 부쉈다 — 목록에서 뺀다
        };

        /** @brief 다 지은 스왑체인을 꺼내 받습니다(짓는 중이면 기다린다). 짓지 못했으면 부술 것이 없는 것으로 적습니다. */
        static void takeBuild( ClosingWindow& window );
        /** @brief 스왑체인 부수기를 렌더 스레드에 한 번 맡깁니다. 렌더 스레드가 붙어 있지 않으면 여기서 부숩니다. */
        static void requestDestroy( ClosingWindow& window );
        /** @brief 이 스레드에서 스왑체인을 부숩니다. 이미 부쉈으면 아무것도 하지 않습니다. */
        static void destroySwapChain( IRHIDevice& device, IRHISwapChain* pSwapChain, Progress& progress );

    private:
        vector<ClosingWindow> _listClosing;
    };
} // namespace sw::editor
