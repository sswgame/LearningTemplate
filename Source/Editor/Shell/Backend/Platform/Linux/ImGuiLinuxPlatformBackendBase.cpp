#include "pch.h"

#include "Editor/Shell/Backend/Platform/Linux/ImGuiLinuxPlatformBackendBase.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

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
        , _composition{}
        , _inputX{ 0.0f }
        , _inputY{ 0.0f }
        , _inputLineHeight{ 0.0f }
        , _inputViewportID{ 0 }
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
        if ( event._message != NativeWindowEvent::kMessageTextInput || event._lParam == 0 )
            return processPlatformEvent( event );
        const WindowTextInputEvent& input = *reinterpret_cast<const WindowTextInputEvent*>( event._lParam );
        if ( input._kind == WindowTextInputKind::Composition )
        {
            _composition.assign( input._text.data(), input._text.size() );
        }
        else
        {
            const string text( input._text ); // AddInputCharactersUTF8 은 널로 끝나는 글을 받는다
            ImGui::GetIO().AddInputCharactersUTF8( text.c_str() );
        }
        return ImGui::GetIO().WantCaptureKeyboard;
    }

    void ImGuiLinuxPlatformBackendBase::drawOverlay()
    {
        if ( _composition.empty() )
            return;
        ImGuiViewport* const pViewport = ImGui::FindViewportByID( _inputViewportID );
        if ( pViewport == nullptr )
            return; // 글 칸의 창이 닫혔다 - 곧 조합도 끝난다
        // 앱 화면 규칙: 강조색은 쓰지 않는다. 팝업 바탕 · 본문 글자에 밑줄로 조합 중임을 보인다(Win32 의 조합 창과 같은 표시).
        ImDrawList* const pDrawList = ImGui::GetForegroundDrawList( pViewport );
        const ImVec2      position( _inputX, _inputY );
        const ImVec2      textSize = ImGui::CalcTextSize( _composition.c_str(), _composition.c_str() + _composition.size() );
        const ImVec2      rectEnd( position.x + textSize.x, position.y + MathUtil::max( textSize.y, _inputLineHeight ) );
        const ImU32       textColor = ImGui::GetColorU32( ImGuiCol_Text );
        pDrawList->AddRectFilled( position, rectEnd, ImGui::GetColorU32( ImGuiCol_PopupBg ) );
        pDrawList->AddText( position, textColor, _composition.c_str(), _composition.c_str() + _composition.size() );
        pDrawList->AddLine( ImVec2( position.x, rectEnd.y - 1.0f ), ImVec2( rectEnd.x, rectEnd.y - 1.0f ), textColor );
    }

    int32 ImGuiLinuxPlatformBackendBase::mapButton( uint8 button )
    {
        static constexpr int32 kArrImGuiMouseButton[]{ ImGuiMouseButton_Left, ImGuiMouseButton_Middle, ImGuiMouseButton_Right, kImGuiMouseBack, kImGuiMouseForward };
        return button < SW_COUNT_OF( kArrImGuiMouseButton ) ? kArrImGuiMouseButton[button] : int32{ constant::invalid_index::kInt32 };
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
        platformIO.Platform_ClipboardUserData  = this;
        platformIO.Platform_SetImeDataFn       = &setIMEDataThunk;
        platformIO.Platform_ImeUserData        = this;
    }

    void ImGuiLinuxPlatformBackendBase::unbindWindow()
    {
        if ( _pWindow != nullptr )
            _pWindow->requestTextInput( WindowTextInputClient::Editor, false );
        ImGuiIO& io = ImGui::GetIO();
        if ( io.BackendPlatformUserData == this )
        {
            ImGuiPlatformIO& platformIO            = ImGui::GetPlatformIO();
            platformIO.Platform_GetClipboardTextFn = nullptr;
            platformIO.Platform_SetClipboardTextFn = nullptr;
            platformIO.Platform_ClipboardUserData  = nullptr;
            platformIO.Platform_SetImeDataFn       = nullptr;
            platformIO.Platform_ImeUserData        = nullptr;
            io.BackendPlatformUserData             = nullptr;
        }
        _pWindow       = nullptr;
        _appliedCursor = ImGuiMouseCursor_COUNT;
    }

    const utf8* ImGuiLinuxPlatformBackendBase::getClipboardTextThunk( ImGuiContext* /*pContext*/ )
    {
        ImGuiLinuxPlatformBackendBase* pBackend     = static_cast<ImGuiLinuxPlatformBackendBase*>( ImGui::GetPlatformIO().Platform_ClipboardUserData );
        const bool                     bNoClipboard = pBackend == nullptr || pBackend->_pWindow == nullptr || pBackend->_pWindow->supportsClipboard() == false;
        if ( bNoClipboard || pBackend->_pWindow->readClipboardText( pBackend->_clipboardText ) == false )
            return nullptr; // 글이 없음. ImGui 는 붙여 넣지 않는다
        return pBackend->_clipboardText.c_str();
    }

    void ImGuiLinuxPlatformBackendBase::setClipboardTextThunk( ImGuiContext* /*pContext*/, const utf8* pText )
    {
        ImGuiLinuxPlatformBackendBase* pBackend     = static_cast<ImGuiLinuxPlatformBackendBase*>( ImGui::GetPlatformIO().Platform_ClipboardUserData );
        const bool                     bCannotWrite = pBackend == nullptr || pBackend->_pWindow == nullptr || pText == nullptr || pBackend->_pWindow->supportsClipboard() == false;
        if ( bCannotWrite )
            return;
        // 복사가 조용히 사라지지 않게 알린다(`PlatformClipboard::writeText` 와 같다). Wayland 는 키 · 버튼 입력의 일련번호가 아직 없으면 실패한다.
        if ( pBackend->_pWindow->writeClipboardText( pText ) == false )
            SW_LOG_WARNING_ID( "ImGuiLinux.ClipboardWriteFailed", "Could not take the clipboard selection (X11: the server refused ownership; Wayland: no key/button input serial yet) - nothing copied" );
    }

    void ImGuiLinuxPlatformBackendBase::setIMEDataThunk( ImGuiContext* /*pContext*/, ImGuiViewport* pViewport, ImGuiPlatformImeData* pData )
    {
        ImGuiLinuxPlatformBackendBase* pBackend = static_cast<ImGuiLinuxPlatformBackendBase*>( ImGui::GetPlatformIO().Platform_ImeUserData );
        const bool                     bHasData = pBackend != nullptr && pBackend->_pWindow != nullptr && pViewport != nullptr && pData != nullptr;
        if ( bHasData )
            pBackend->applyIMEData( *pViewport, *pData );
    }

    void ImGuiLinuxPlatformBackendBase::applyIMEData( const ImGuiViewport& viewport, const ImGuiPlatformImeData& data )
    {
        _pWindow->requestTextInput( WindowTextInputClient::Editor, data.WantVisible );
        if ( data.WantVisible == false )
            return;
        _inputX          = data.InputPos.x;
        _inputY          = data.InputPos.y;
        _inputLineHeight = data.InputLineHeight;
        _inputViewportID = viewport.ID;
        // 입력기의 자리는 키보드 포커스를 가진 창 기준이다 - ImGui 는 글 칸이 있는 뷰포트를 알리고 그 창이 포커스를 가진다.
        WindowTextInputArea area;
        area._position   = int2{ static_cast<int32>( data.InputPos.x - viewport.Pos.x ), static_cast<int32>( data.InputPos.y - viewport.Pos.y ) };
        area._lineHeight = static_cast<int32>( data.InputLineHeight );
        _pWindow->setTextInputArea( area );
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
