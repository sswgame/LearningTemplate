#include "pch.h"

#include "Engine/Rendering/Graphics/Diagnostics/GPUPixelInspectorSubsystem.h"

#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

namespace sw
{
    void GPUPixelInspectorSubsystem::requestPixelInspection( uint32 x, uint32 y, string_view attachment )
    {
        scoped_lock<mutex> lock{ _mutex };
        _selection._pixelX = x;
        _selection._pixelY = y;
        _pendingAttachment = string( attachment );
        _pendingX          = x;
        _pendingY          = y;
        _bDumpPending      = SW_TRUE;
    }

    void GPUPixelInspectorSubsystem::selectThread( uint32 thread )
    {
        scoped_lock<mutex> lock{ _mutex };
        _selection._thread = thread;
    }

    void GPUPixelInspectorSubsystem::selectVertex( uint32 vertex )
    {
        scoped_lock<mutex> lock{ _mutex };
        _selection._vertex = vertex;
    }

    void GPUPixelInspectorSubsystem::selectPrimitive( uint32 primitive )
    {
        scoped_lock<mutex> lock{ _mutex };
        _selection._primitive = primitive;
    }

    void GPUPixelInspectorSubsystem::clearSelection()
    {
        scoped_lock<mutex> lock{ _mutex };
        _selection = GPUMessageSelection{};
    }

    GPUMessageSelection GPUPixelInspectorSubsystem::getSelection() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _selection;
    }

    void GPUPixelInspectorSubsystem::setVisualizedAttachment( string_view attachment )
    {
        scoped_lock<mutex> lock{ _mutex };
        _visualizedAttachment = string( attachment );
        _bVisualizing.store( attachment.empty() ? SW_FALSE : SW_TRUE );
    }

    bool GPUPixelInspectorSubsystem::tryGetVisualizedAttachment( string& outAttachment ) const
    {
        if ( _bVisualizing.load() == SW_FALSE )
            return false;
        scoped_lock<mutex> lock{ _mutex };
        outAttachment = _visualizedAttachment;
        return outAttachment.empty() == false;
    }

    bool GPUPixelInspectorSubsystem::takeAttachmentDump( uint32& outX, uint32& outY, string& outAttachment )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _bDumpPending == SW_FALSE )
            return false;
        outX          = _pendingX;
        outY          = _pendingY;
        outAttachment = _pendingAttachment;
        _bDumpPending = SW_FALSE;
        return true;
    }

    // 픽셀 검사기의 선택 — 백엔드를 바꿔도 같은 실행의 것이다(개발 명령이 쓰고 렌더러가 읽는다).
    SW_ENGINE_SUBSYSTEM_SLOT( GPUPixelInspectorSubsystem );
    SW_ENGINE_SUBSYSTEM( GPUPixelInspectorSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
