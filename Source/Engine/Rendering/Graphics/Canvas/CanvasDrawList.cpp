#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    static_assert( CanvasBatch::kMaxTextureCount == shaderslot::kCanvasTextureCount, "CanvasBatch::kMaxTextureCount must match SW_CANVAS_TEXTURE_COUNT (binding_slots.hlsli)" );
    static_assert( sizeof( RHILogicalRect ) == sizeof( uint32 ) * 4, "batches compare scissors as bytes - RHILogicalRect must have no padding" );

    namespace
    {
        struct CanvasDrawListInternal
        {
            /**
             * @brief @p source 의 텍스처를 @p target 에 넣을 슬롯을 정합니다. 모두 들어가면 true 를 반환하고 @p outSlots 에 원래 번호 → 새 번호가 담깁니다.
             * @details 들어가지 않으면 @p target 을 바꾸지 않는다(새로 넣을 수를 먼저 센다). 배치를 복사하지 않는 이유는, 복사하면 위젯 캐시마다 텍스처 참조(shared_ptr)의
             *          원자적 증감이 발생하기 때문이다. 한 일괄의 텍스처는 서로 다르다(칠하기 도구가 addTexture 로 넣는다).
             */
            static bool mergeTextures( CanvasBatch& target, const CanvasBatch& source, uint32 ( &outSlots )[CanvasBatch::kMaxTextureCount] )
            {
                uint32 missingCount = 0;
                for ( uint32 index = 0; index < source._textureCount; ++index )
                {
                    if ( target.findTexture( source._textureArray[index] ).has_value() == false )
                        ++missingCount;
                }
                if ( target._textureCount + missingCount > CanvasBatch::kMaxTextureCount )
                    return false;
                for ( uint32 index = 0; index < source._textureCount; ++index )
                {
                    outSlots[index] = *target.addTexture( source._textureArray[index] );
                }
                return true;
            }

            /** @brief 텍스처 번호를 바꾸지 않는 슬롯 매핑이면 true 입니다(사각형을 통째로 복사해도 됩니다). */
            static bool isIdentitySlotMap( const uint32 ( &slots )[CanvasBatch::kMaxTextureCount], uint32 textureCount )
            {
                for ( uint32 index = 0; index < textureCount; ++index )
                {
                    if ( slots[index] != index )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    bool CanvasTextureRef::isEqual( const CanvasTextureRef& other ) const
    {
        return _texture == other._texture && _texturePath == other._texturePath && _atlasPage == other._atlasPage;
    }

    bool CanvasBatch::hasSameScissor( const optional<RHILogicalRect>& scissor ) const
    {
        if ( ( _bScissor != SW_FALSE ) != scissor.has_value() )
            return false;
        return scissor.has_value() == false || Memory::compare( &_scissor, &*scissor, sizeof( RHILogicalRect ) ) == 0;
    }

    bool CanvasBatch::hasSameScissor( const CanvasBatch& other ) const
    {
        if ( other._bScissor == SW_FALSE )
            return hasSameScissor( nullopt );
        return hasSameScissor( other._scissor );
    }

    optional<uint32> CanvasBatch::findTexture( const CanvasTextureRef& texture ) const
    {
        for ( uint32 slot = 0; slot < _textureCount; ++slot )
        {
            if ( _textureArray[slot].isEqual( texture ) )
                return slot;
        }
        return nullopt;
    }

    optional<uint32> CanvasBatch::addTexture( const CanvasTextureRef& texture )
    {
        optional<uint32> slot = findTexture( texture );
        if ( slot.has_value() || _textureCount >= kMaxTextureCount )
            return slot;
        _textureArray[_textureCount] = texture;
        return _textureCount++;
    }

    void CanvasDrawList::clear()
    {
        _quads.clear();
        _batches.clear();
        _targetSize = float2{};
    }

    void CanvasDrawList::appendDrawList( const CanvasDrawList& source, float32 opacity )
    {
        for ( const CanvasBatch& sourceBatch : source._batches )
        {
            if ( sourceBatch._quadCount == 0 )
                continue;
            uint32 slots[CanvasBatch::kMaxTextureCount]{};
            bool   bMerged = false;
            if ( _batches.empty() == false && _batches.back().hasSameScissor( sourceBatch ) )
                bMerged = CanvasDrawListInternal::mergeTextures( _batches.back(), sourceBatch, slots );
            if ( bMerged == false )
            {
                CanvasBatch& batch = _batches.emplace_back( sourceBatch );
                batch._firstQuad   = static_cast<uint32>( _quads.size() );
                batch._quadCount   = 0;
                for ( uint32 index = 0; index < CanvasBatch::kMaxTextureCount; ++index )
                {
                    slots[index] = index;
                }
            }
            // 사각형은 통째로 복사하고, 텍스처 번호가 바뀐 배치만 번호를 다시 매긴다(사각형마다 push_back 하지 않는다).
            const size_t firstNew = _quads.size();
            _quads.insert( _quads.end(), source._quads.begin() + sourceBatch._firstQuad,
                           source._quads.begin() + sourceBatch._firstQuad + sourceBatch._quadCount );
            if ( CanvasDrawListInternal::isIdentitySlotMap( slots, sourceBatch._textureCount ) == false )
            {
                for ( size_t quadIndex = firstNew; quadIndex < _quads.size(); ++quadIndex )
                {
                    CanvasQuad& quad = _quads[quadIndex];
                    if ( quad._textureSlot != CanvasQuad::kNoTextureSlot )
                        quad._textureSlot = slots[quad._textureSlot];
                }
            }
            if ( opacity != 1.0f )
            {
                for ( size_t quadIndex = firstNew; quadIndex < _quads.size(); ++quadIndex )
                {
                    _quads[quadIndex]._color._w *= opacity;
                    _quads[quadIndex]._borderColor._w *= opacity;
                }
            }
            _batches.back()._quadCount += sourceBatch._quadCount;
        }
    }

    bool CanvasDrawList::isSameContent( const CanvasDrawList& other ) const
    {
        const bool bSameCounts = _quads.size() == other._quads.size() && _batches.size() == other._batches.size();
        if ( bSameCounts == false || ( _targetSize == other._targetSize ) == false )
            return false;
        if ( _quads.empty() == false && Memory::compare( _quads.data(), other._quads.data(), _quads.size() * sizeof( CanvasQuad ) ) != 0 )
            return false;
        for ( size_t index = 0; index < _batches.size(); ++index )
        {
            const CanvasBatch& lhs            = _batches[index];
            const CanvasBatch& rhs            = other._batches[index];
            const bool         bBatchMismatch = lhs._firstQuad != rhs._firstQuad || lhs._quadCount != rhs._quadCount || lhs._textureCount != rhs._textureCount ||
                                                lhs.hasSameScissor( rhs ) == false;
            if ( bBatchMismatch )
                return false;
            for ( uint32 slot = 0; slot < lhs._textureCount; ++slot )
            {
                if ( lhs._textureArray[slot].isEqual( rhs._textureArray[slot] ) == false )
                    return false;
            }
        }
        return true;
    }

    const CanvasDrawList& CanvasFrameData::getMainOutput() const
    {
        static const CanvasDrawList kEmpty{};
        return _pMainOutput != nullptr ? *_pMainOutput : kEmpty;
    }

    const CanvasDrawList& CanvasFrameData::getDevOverlay() const
    {
        static const CanvasDrawList kEmpty{};
        return _pDevOverlay != nullptr ? *_pDevOverlay : kEmpty;
    }

    void CanvasFrameData::clear()
    {
        _pMainOutput.reset();
        _pDevOverlay.reset();
        _devOverlayRevision = 0;
        _targets.clear();
        _anchors.clear();
        _markers.clear();
        _markerView      = CanvasMarkerView{};
        _contentRevision = 0;
        _colorVisionMode = 0;
    }
} // namespace sw
