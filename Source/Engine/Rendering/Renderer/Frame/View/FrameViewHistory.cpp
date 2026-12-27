#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewHistory.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"

namespace sw
{
    bool FrameViewHistory::ensure( IRHIDevice& device, const RHITextureDesc& desc, const utf8* pDebugName )
    {
        const RHITextureEnsureResult first  = _textureArray[0].ensure( device, desc, pDebugName );
        const RHITextureEnsureResult second = first == RHITextureEnsureResult::Failed || _layout == FrameViewHistoryLayout::Copy ? RHITextureEnsureResult::Kept : _textureArray[1].ensure( device, desc, pDebugName );
        if ( first == RHITextureEnsureResult::Failed || second == RHITextureEnsureResult::Failed )
        {
            release( &device );
            return false;
        }
        if ( first == RHITextureEnsureResult::Created || second == RHITextureEnsureResult::Created )
        {
            _bHasContent = _bWritten; // 이번 프레임에 쓰기로 정한 뒤 만들었으면 이 프레임 끝에는 내용이 있다
            _bReset      = SW_TRUE;
        }
        return true;
    }

    void FrameViewHistory::release( IRHIDevice* pDevice )
    {
        for ( RHITextureSlot& texture : _textureArray )
        {
            texture.release( pDevice );
        }
        _bWritten    = SW_FALSE;
        _bReset      = SW_TRUE;
        _bHasContent = SW_FALSE;
    }
} // namespace sw
