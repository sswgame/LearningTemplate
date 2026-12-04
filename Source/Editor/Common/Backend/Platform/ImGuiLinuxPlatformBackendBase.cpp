#include "pch.h"

#include "Editor/Common/Backend/Platform/ImGuiLinuxPlatformBackendBase.h"

#include "Engine/Window/GenericWindow.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /** @brief 0 이하 프레임 시간을 대신하는 값입니다. ImGui 는 `DeltaTime` 이 0 보다 커야 한다고 단언한다. */
        constexpr float32 kMinimumDeltaSeconds = 0.00001f;
    } // namespace

    ImGuiLinuxPlatformBackendBase::ImGuiLinuxPlatformBackendBase()
        : _pWindow{ nullptr }
        , _timer{}
        , _clipboardText{}
        , _textInput{}
        , _appliedCursor{ ImGuiMouseCursor_COUNT }
    {
    }

    void ImGuiLinuxPlatformBackendBase::newFrame()
    {
        if ( _pWindow == nullptr )
            return;
        // 창이 구성 이벤트(ConfigureNotify · xdg configure)로 아는 크기다. 스왑체인도 이 값으로 바뀐다.
        ImGuiIO& io    = ImGui::GetIO();
        io.DisplaySize = ImVec2( static_cast<float32>( _pWindow->getWidth() ), static_cast<float32>( _pWindow->getHeight() ) );
        refreshMonitors();

        io.DeltaTime = _timer.lap().toSecondsFloat32();
        if ( io.DeltaTime <= 0.0f )
            io.DeltaTime = kMinimumDeltaSeconds;

        pollInput( io );
        updateCursor( io );
    }

    bool ImGuiLinuxPlatformBackendBase::processEvent( const NativeWindowEvent& event )
    {
        if ( _textInput.processEvent( event ) )
            return ImGui::GetIO().WantCaptureKeyboard;
        return processPlatformEvent( event );
    }

    void ImGuiLinuxPlatformBackendBase::drawOverlay()
    {
        _textInput.drawComposition();
    }

    float32 ImGuiLinuxPlatformBackendBase::getDPIScale() const
    {
        if ( _pWindow == nullptr )
            return 1.0f;
        const float32 scale = _pWindow->getContentScale();
        return scale > 0.0f ? scale : 1.0f;
    }

    void ImGuiLinuxPlatformBackendBase::bindWindow( GenericWindow& window, const utf8* pPlatformName )
    {
        _pWindow = &window;
        _timer.restart();

        ImGuiIO& io                = ImGui::GetIO();
        io.BackendPlatformUserData = this;
        io.BackendPlatformName     = pPlatformName;
        io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;

        ImGuiPlatformIO& platformIO            = ImGui::GetPlatformIO();
        platformIO.Platform_GetClipboardTextFn = &getClipboardTextThunk;
        platformIO.Platform_SetClipboardTextFn = &setClipboardTextThunk;
        _textInput.initialize( window );
    }

    void ImGuiLinuxPlatformBackendBase::unbindWindow()
    {
        _textInput.shutdown();
        ImGuiIO& io = ImGui::GetIO();
        if ( io.BackendPlatformUserData == this )
        {
            ImGuiPlatformIO& platformIO            = ImGui::GetPlatformIO();
            platformIO.Platform_GetClipboardTextFn = nullptr;
            platformIO.Platform_SetClipboardTextFn = nullptr;
            io.BackendPlatformUserData             = nullptr;
        }
        _pWindow       = nullptr;
        _appliedCursor = ImGuiMouseCursor_COUNT;
    }

    ImGuiLinuxPlatformBackendBase* ImGuiLinuxPlatformBackendBase::getActive()
    {
        return static_cast<ImGuiLinuxPlatformBackendBase*>( ImGui::GetIO().BackendPlatformUserData );
    }

    const utf8* ImGuiLinuxPlatformBackendBase::getClipboardTextThunk( ImGuiContext* pContext )
    {
        (void)pContext;
        ImGuiLinuxPlatformBackendBase* pBackend     = getActive();
        const bool                     bNoClipboard = pBackend == nullptr || pBackend->_pWindow == nullptr || pBackend->_pWindow->supportsClipboard() == false;
        if ( bNoClipboard || pBackend->_pWindow->readClipboardText( pBackend->_clipboardText ) == false )
            return nullptr; // 글이 없음. ImGui 는 붙여 넣지 않는다
        return pBackend->_clipboardText.c_str();
    }

    void ImGuiLinuxPlatformBackendBase::setClipboardTextThunk( ImGuiContext* pContext, const utf8* pText )
    {
        (void)pContext;
        ImGuiLinuxPlatformBackendBase* pBackend     = getActive();
        const bool                     bCannotWrite = pBackend == nullptr || pBackend->_pWindow == nullptr || pText == nullptr || pBackend->_pWindow->supportsClipboard() == false;
        if ( bCannotWrite )
            return;
        // 복사가 조용히 사라지지 않게 알린다(`PlatformClipboard::writeText` 와 같다). Wayland 는 키 · 버튼 입력의 일련번호가 아직 없으면 실패한다.
        if ( pBackend->_pWindow->writeClipboardText( pText ) == false )
            SW_LOG_WARNING_ID( "ImGuiLinux.ClipboardWriteFailed", "Could not take the clipboard selection (X11: the server refused ownership; Wayland: no key/button input serial yet) - nothing copied" );
    }

    void ImGuiLinuxPlatformBackendBase::updateCursor( const ImGuiIO& io )
    {
        const ImGuiMouseCursor cursor = ImGui::GetMouseCursor();
        if ( ( io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange ) != 0 || cursor == _appliedCursor )
            return;
        if ( applyMouseCursor( cursor ) )
            _appliedCursor = cursor;
    }
} // namespace sw::editor
