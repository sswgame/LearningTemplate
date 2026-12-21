/**
 * @file ImGuiLinuxPlatformBackendBase.h
 * @brief X11 · Wayland ImGui 플랫폼 백엔드가 함께 쓰는 창 접착(클립보드 · 커서 · 글 입력 · 프레임 시간 · DPI)입니다.
 * @details 클립보드와 커서 모양은 창 종류를 가르지 않고 `GenericWindow` 의 능력 질의로 잇는다. 창 시스템마다 다른 입력 이벤트 · 모니터 · 커서를 거는 길만 파생이 채운다.
 *          Godot 의 `DisplayServerX11` · `DisplayServerWayland` 가 공통 기반 위에서 나뉘는 것과 같은 자리다.
 *          글 입력: 창의 입력기(`GenericWindow::requestTextInput` · `kMessageTextInput`)를 ImGui 에 잇는다. Win32 는 ImGui 내장(`Platform_SetImeDataFn` 기본 구현, IMM32)과
 *          OS 의 조합 창이 맡는다. X11 · Wayland 는 조합 글을 받는 쪽이 그려야 하는데(`XIMPreeditCallbacks` · `zwp_text_input_v3`) ImGui 글 칸은 조합 글을 모르므로
 *          글 커서 자리에 덧그린다(SDL · GLFW 예제의 조합 표시와 같은 자리). 조합이 없으면 그리는 것이 없어 스크린샷이 바뀌지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Common/Backend/IImGuiPlatformBackend.h"

struct ImGuiContext;
struct ImGuiIO;
struct ImGuiPlatformImeData;
struct ImGuiViewport;

namespace sw::editor
{
    /** @class ImGuiLinuxPlatformBackendBase @brief 파일 머리말 참고. */
    class ImGuiLinuxPlatformBackendBase : public IImGuiPlatformBackend
    {
    public:
        /** @brief ImGui 마우스 버튼 번호의 뒤로 · 앞으로 버튼입니다(`ImGuiKey_MouseX1` · `MouseX2`). ImGui 가 이름을 주지 않아 두 백엔드가 이 상수를 쓴다. */
        static constexpr int32 kImGuiMouseBack    = 3;
        static constexpr int32 kImGuiMouseForward = 4;

        /** @brief 화면 크기 · 모니터 · 프레임 시간 · 창 시스템 입력 · 커서를 이 차례로 갱신합니다. 창이 없으면 하지 않는다. */
        void newFrame() final;
        /** @brief 글 이벤트(`kMessageTextInput`)는 여기서 ImGui 에 넣고, 나머지는 `processPlatformEvent` 로 넘깁니다. */
        bool processEvent( const NativeWindowEvent& event ) final;
        /** @brief 조합 중 글을 글 커서 자리에 그립니다. `ImGui::Render` 앞에 부른다. */
        void drawOverlay() final;
        /** @brief 창의 내용 배율입니다. 창이 없거나 0 이하면 1 입니다. */
        float32 getDPIScale() const final;

    protected:
        ImGuiLinuxPlatformBackendBase();

        /**
         * @brief @p window 를 잇고 ImGui 에 이 백엔드(`BackendPlatformUserData`) · 이름 · 마우스 커서 능력 · 클립보드 콜백 · 글 입력을 겁니다. 파생의 `initialize` 가 창 종류를 확인한 뒤 부른다.
         * @details 활성 백엔드의 주인은 ImGui 컨텍스트다(콜백이 거기서 찾는다). 프로세스 정적 포인터를 두지 않는다.
         */
        void bindWindow( GenericWindow& window, const utf8* pPlatformName );
        /** @brief `bindWindow` 가 건 것을 풉니다. 초기화한 적이 없어도(실패를 수습하는 경로) 안전하고, 활성 백엔드가 이 백엔드일 때만 ImGui 쪽 끈을 푼다. */
        void unbindWindow();

        /** @brief 지금 ImGui 컨텍스트에 걸린 백엔드입니다(`bindWindow` 가 건다). 걸려 있지 않으면 nullptr 입니다. */
        static ImGuiLinuxPlatformBackendBase* getActive();
        /** @brief X11 백엔드를 만듭니다. 정의는 X11 백엔드 파일이고, Wayland 가 아닌 창의 `createPlatformBackendFor` 가 부른다. */
        static unique_ptr<IImGuiPlatformBackend> createX11();

        /**
         * @brief `PlatformInputEvent::_button` 순서(DOM — 0 왼쪽 · 1 가운데 · 2 오른쪽 · 3 뒤로 · 4 앞으로)의 단추 번호를 ImGui 마우스 버튼 번호로 바꿉니다. 모르는 버튼은 -1 입니다.
         * @details X11 은 제 단추 번호를 이 순서로 옮긴 뒤 부른다 — 어느 ImGui 버튼이 어느 단추인지는 이 표 하나가 안다.
         */
        [[nodiscard]] static int32 mapButton( uint8 button );

        GenericWindow* getWindow() const { return _pWindow; }
        /** @brief 마지막으로 건 ImGui 커서(`ImGuiMouseCursor`)입니다. 아직 걸지 않았으면 `ImGuiMouseCursor_COUNT` 입니다. */
        int32 getAppliedMouseCursor() const { return _appliedCursor; }

        /** @brief ImGui 모니터 목록을 맞춥니다. `newFrame` 이 프레임마다 부른다. */
        virtual void refreshMonitors() = 0;
        /** @brief 창 시스템 입력 이벤트를 ImGui 에 넣습니다. ImGui 가 입력을 가져가면 true 입니다. */
        virtual bool processPlatformEvent( const NativeWindowEvent& event ) = 0;
        /** @brief 이벤트로 오지 않는 입력을 프레임마다 읽습니다(X11 포인터). 기본은 할 일이 없다. */
        virtual void pollInput( ImGuiIO& io ) { (void)io; }
        /** @brief ImGui 커서 @p cursor(`ImGuiMouseCursor`)를 창에 겁니다. 못 걸었으면 false 이고 다음 프레임에 다시 건다. */
        [[nodiscard]] virtual bool applyMouseCursor( int32 cursor ) = 0;

    private:
        static const utf8* getClipboardTextThunk( ImGuiContext* pContext );
        static void        setClipboardTextThunk( ImGuiContext* pContext, const utf8* pText );
        /** @brief `Platform_SetImeDataFn` 입니다. ImGui 가 글 커서를 옮기거나 글 칸을 켜고 끌 때 활성 백엔드의 `applyIMEData` 를 부른다. */
        static void setIMEDataThunk( ImGuiContext* pContext, ImGuiViewport* pViewport, ImGuiPlatformImeData* pData );
        void        applyIMEData( const ImGuiViewport& viewport, const ImGuiPlatformImeData& data );
        /** @brief ImGui 가 권하는 커서를 바뀔 때만 겁니다. `HasMouseCursors` 를 알리고 걸지 않으면 커서가 늘 그대로다. */
        void updateCursor( const ImGuiIO& io );

    private:
        GenericWindow* _pWindow;
        Stopwatch      _timer;
        string         _clipboardText; ///< `Platform_GetClipboardTextFn` 이 돌려주는 글(다음 호출까지 살아 있어야 한다)
        string         _composition;   ///< 입력기의 조합 중 글(UTF-8)
        float32        _inputX;        ///< 글 커서(ImGui 좌표)
        float32        _inputY;
        float32        _inputLineHeight;
        uint32         _inputViewportID; ///< 글 커서가 있는 뷰포트(`ImGuiID`)
        int32          _appliedCursor;   ///< 창에 건 `ImGuiMouseCursor`. 처음에는 `ImGuiMouseCursor_COUNT` 라 첫 프레임에 건다
    };
} // namespace sw::editor
