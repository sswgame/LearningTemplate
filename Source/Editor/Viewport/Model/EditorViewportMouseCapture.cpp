#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportMouseCapture.h"

namespace sw::editor
{
    EditorViewportMouseCapture::EditorViewportMouseCapture()
        : _pMouseOwner{ nullptr }
        , _currentFrame{ 0 }
        , _renewedFrame{ 0 }
    {
    }

    void EditorViewportMouseCapture::beginFrame( uint64 frameIndex )
    {
        if ( frameIndex == _currentFrame )
            return;
        // 지난 프레임에 아무도 다시 잡지 않았으면 소유자의 그리기 함수가 돌지 않은 것이다 — 풀 기회를 놓쳤으니 회수한다
        if ( _pMouseOwner != nullptr && _renewedFrame != _currentFrame )
            _pMouseOwner = nullptr;
        _currentFrame = frameIndex;
    }

    void EditorViewportMouseCapture::acquire( const void* pOwner )
    {
        _pMouseOwner  = pOwner;
        _renewedFrame = _currentFrame;
    }

    void EditorViewportMouseCapture::release( const void* pOwner )
    {
        if ( _pMouseOwner == pOwner )
            _pMouseOwner = nullptr;
    }
} // namespace sw::editor
