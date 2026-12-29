#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"

#include "Core/Diagnostics/CallStackCapture.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIGeometryBindings.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /**
         * @brief `report*` 를 부른 자리의 콜 스택 글입니다. 고칠 곳이 곧 그 호출자라 함께 남긴다.
         * @details `report*` 안에서 바로 뜰 때(건너뛰기 2)와 같은 자리부터 뜨도록 이 함수 몫 하나를 더 건너뛴다. 인라인되면 수가 어긋나 막는다.
         */
        SW_NOINLINE string symbolizeReportCaller()
        {
            CallStack stack{};
            CallStackCapture::capture( stack, 3 );
            return CallStackCapture::symbolize( stack );
        }
    } // namespace

    RHIDrawDiagnostics::RHIDrawDiagnostics( const IRHIDevice& owner )
        : _pOwner{ &owner }
        , _reportCount{ 0 }
    {
    }

    uint32 RHIDrawDiagnostics::countReport() const
    {
        // 잃은 장치의 기록은 어차피 버려진다. 만들지 못한 리스트 · 첨부 때문에 버린 드로우는 손실의 결과라 알리지 않는다(손실은 reportDeviceLost 가 한 번 알렸다).
        if ( _pOwner->isDeviceLost() )
            return kMaxReportedDraw;
        return _reportCount.fetch_add( 1u, std::memory_order_relaxed );
    }

    const utf8* RHIDrawDiagnostics::getBackendName() const
    {
        return _pOwner->getBackendName();
    }

    void RHIDrawDiagnostics::reportDestroyedVertexBuffer( RHIBufferHandle handle ) const
    {
        if ( countReport() < kMaxReportedDraw )
            SW_LOG_ERROR_ID( "RHI.DrawSkippedVertexBufferDestroyed", "%# draw skipped: its vertex buffer (handle %#) was destroyed while bound - rebind before drawing", getBackendName(), handle.getPacked() );
    }

    void RHIDrawDiagnostics::reportDrawWithoutRenderPass() const
    {
        if ( countReport() < kMaxReportedDraw )
            SW_LOG_ERROR_ID( "RHI.DrawSkippedNoRenderPass", "%# draw skipped: no render pass is open - something ended the pass (a buffer update inside it?) or the draw was recorded before beginRenderPass", getBackendName() );
    }

    void RHIDrawDiagnostics::reportBufferUpdateInsideRenderPass( const utf8* pWhat ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 업로드를 패스 앞으로 옮길 곳
        SW_LOG_ERROR_ID( "RHI.BufferUpdateInsideRenderPass", "%# %#: a buffer update inside an open render pass - the pass is ended and draws after it in that pass are dropped. Upload before beginRenderPass\n%#",
                         getBackendName(), pWhat, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportRenderPassInterrupted( const utf8* pOperation ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 패스를 먼저 닫거나 입력을 패스 앞으로 옮길 곳
        SW_LOG_ERROR_ID( "RHI.RenderPassInterrupted", "%# render pass interrupted by %#: work that cannot run inside a pass ended the open pass - draws after it in that pass are dropped. "
                                                      "Call endRenderPass first, or bind inputs before beginRenderPass\n%#",
                         getBackendName(), pOperation, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportNullTexture( const utf8* pOperation ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 0 을 만든 쪽(없는 첨부 · 선언하지 않은 접근)
        SW_LOG_ERROR_ID( "RHI.NullTextureHandle", "%# %#: texture handle 0 is invalid - the call was dropped. The back buffer is kRHIBackBufferTexture; 0 comes from a missing attachment or an undeclared graph access\n%#",
                         getBackendName(), pOperation, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportUnusableRenderTarget( RHITextureHandle texture, const utf8* pReason ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 텍스처를 만든 서술이나 패스의 타깃을 고칠 곳
        SW_LOG_ERROR_ID( "RHI.RenderPassTargetUnusable", "%# beginRenderPass: texture %# %# - the pass was not opened and its draws are dropped\n%#", getBackendName(), texture.getPacked(),
                         pReason, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportConstantBufferRewrite( RHIBufferHandle handle, uint32 offset ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 버퍼를 나눌 곳
        SW_LOG_ERROR_ID( "RHI.ConstantBufferRewrittenInFrame", "%# constant buffer %# (offset %#) was written twice in one frame - earlier draws read the last value. Give each value its own buffer (EngineConstantRing)\n%#",
                         getBackendName(), handle.getPacked(), offset, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportShaderSlotOutOfRange( const utf8* pOperation, uint32 slot, uint32 firstSlot, uint32 endSlot ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 슬롯 번호를 고칠 곳
        SW_LOG_ERROR_ID( "RHI.ShaderSlotOutOfRange", "%# %#: slot %# is outside [%#, %#) - the binding was dropped\n%#", getBackendName(), pOperation, slot, firstSlot, endSlot, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportRootConstantsOverflow( const utf8* pOperation, uint32 firstDword, uint32 count, uint32 capacity ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller();
        SW_LOG_ERROR_ID( "RHI.RootConstantsOverflow", "%# %#: %# dwords at %# do not fit the %#-dword root constant block - the write was dropped\n%#", getBackendName(), pOperation, count, firstDword,
                         capacity, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportRootConstantsMismatch( const utf8* pOperation, uint32 requiredDwords, uint32 writtenMask, uint32 mismatchMask ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        uint32 firstDword = 0;
        while ( firstDword + 1u < shaderslot::kRootConstantDwords && ( ( mismatchMask >> firstDword ) & 1u ) == 0 )
        {
            ++firstDword;
        }
        const bool   bOutside = firstDword >= requiredDwords;
        const string caller   = symbolizeReportCaller(); // C++ 상수 묶음을 셰이더 블록에 맞출 곳
        SW_LOG_ERROR_ID( "RHI.RootConstantsMismatch",
                         "%# %#: root constant dword %# %# - the bound PSO's shader block (SwRootConstants) reads %# dwords and the C++ writes since the PSO was set cover mask %#. "
                         "Make the C++ constants match the shader block\n%#",
                         getBackendName(), pOperation, firstDword, bOutside ? "is written but lies outside the shader block" : "is read by the shader but was not written", requiredDwords,
                         writtenMask, caller.c_str() );
    }

    void RHIDrawDiagnostics::reportDescriptorNotRegistered( const utf8* pType, uint32 slot, RHIDescriptorIndex index ) const
    {
        if ( countReport() >= kMaxReportedDraw )
            return;
        const string caller = symbolizeReportCaller(); // 놓은 번호를 아직 쥔 쪽(크기 바뀜 · 다시 만들기 뒤의 낡은 번호)
        SW_LOG_ERROR_ID( "RHI.DescriptorNotRegistered", "%# shader slot %# %#: descriptor index %# is not registered (released, or another kind of index) - the slot is left empty\n%#",
                         getBackendName(), pType, slot, index.getValue(), caller.c_str() );
    }

    void RHIDrawDiagnostics::reportIndexBufferUnbound() const
    {
        if ( countReport() < kMaxReportedDraw )
            SW_LOG_ERROR_ID( "RHI.DrawSkippedIndexBufferUnbound", "%# indexed draw skipped: no index buffer is bound - call setIndexBuffer before an indexed draw", getBackendName() );
    }

    void RHIDrawDiagnostics::reportDestroyedIndexBuffer( RHIBufferHandle handle ) const
    {
        if ( countReport() < kMaxReportedDraw )
            SW_LOG_ERROR_ID( "RHI.DrawSkippedIndexBufferDestroyed", "%# indexed draw skipped: its index buffer (handle %#) was destroyed while bound - rebind before drawing", getBackendName(), handle.getPacked() );
    }

    bool RHIDrawDiagnostics::validateVertexSlotsBound( const RHIVertexLayout& input, const RHIGeometryBindings& bindings ) const
    {
        const uint32           vertexSlotMask   = input._slotMask;
        const MeshVertexFormat meshVertexFormat = input._format;
        for ( uint32 slot = 0; slot < constant::render::kVertexBufferSlotCount; ++slot )
        {
            if ( ( vertexSlotMask & ( 1u << slot ) ) == 0 )
                continue;
            const RHIBufferBinding& binding        = bindings._arrVertexSlot[slot];
            const uint32            expectedStride = constant::render::MeshVertexTable::getVertexSlotStride( meshVertexFormat, slot );
            if ( binding._buffer != nullptr && binding._stride == expectedStride )
                continue;
            if ( countReport() >= kMaxReportedDraw )
                return false;
            const string caller = symbolizeReportCaller(); // 그 드로우를 기록한 패스(줄에 패스 이름 · PSO 가 없어 로그만으로 패스를 가를 수 없었다)
            if ( binding._buffer == nullptr )
            {
                SW_LOG_ERROR_ID( "RHI.DrawSkippedVertexSlotUnbound",
                                 "%# draw skipped: its vertex shader reads vertex buffer slot %# but no buffer is bound - bind the mesh streams (slots 0 and 2) or instance slot stream (slot 1), or drop VertexInput from a shader that builds its vertices\n%#",
                                 getBackendName(), slot, caller.c_str() );
            }
            else
            {
                SW_LOG_ERROR_ID( "RHI.DrawSkippedVertexStrideMismatch",
                                 "%# draw skipped: vertex buffer slot %# has %#-byte elements but the PSO's mesh vertex format (%#) reads %#-byte elements - build the PSO with the mesh's vertex format\n%#",
                                 getBackendName(), slot, binding._stride, static_cast<uint32>( meshVertexFormat ), expectedStride, caller.c_str() );
            }
            return false;
        }
        return true;
    }
} // namespace sw
