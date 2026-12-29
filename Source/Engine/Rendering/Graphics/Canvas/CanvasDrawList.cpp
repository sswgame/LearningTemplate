#include "pch.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    static_assert( CanvasDrawList::Batch::kMaxTextureCount == shaderslot::kCanvasTextureCount, "CanvasBatch::kMaxTextureCount must match SW_CANVAS_TEXTURE_COUNT (binding_slots.hlsli)" );
    static_assert( sizeof( RHILogicalRect ) == sizeof( uint32 ) * 4, "batches compare scissors as bytes - RHILogicalRect must have no padding" );

    namespace
    {
        struct CanvasDrawListInternal
        {
            /**
             * @brief @p source 의 텍스처를 @p target 에 넣을 슬롯을 정합니다. 모두 들어가면 true 를 반환하고 @p outArrSlot 에 원래 번호 → 새 번호가 담깁니다.
             * @details 들어가지 않으면 @p target 을 바꾸지 않는다(새로 넣을 수를 먼저 센다). 배치를 복사하지 않는 이유는, 복사하면 위젯 캐시마다 텍스처 참조(shared_ptr)의
             *          원자적 증감이 발생하기 때문이다. 한 일괄의 텍스처는 서로 다르다(칠하기 도구가 addTexture 로 넣는다).
             */
            static bool mergeTextures( CanvasDrawList::Batch& target, const CanvasDrawList::Batch& source, uint32 ( &outArrSlot )[CanvasDrawList::Batch::kMaxTextureCount] )
            {
                uint32 missingCount = 0;
                for ( uint32 index = 0; index < source._textureCount; ++index )
                {
                    if ( target.findTexture( source._arrTexture[index] ).has_value() == false )
                        ++missingCount;
                }
                if ( target._textureCount + missingCount > CanvasDrawList::Batch::kMaxTextureCount )
                    return false;
                for ( uint32 index = 0; index < source._textureCount; ++index )
                {
                    outArrSlot[index] = *target.addTexture( source._arrTexture[index] );
                }
                return true;
            }

            /** @brief 텍스처 번호를 바꾸지 않는 슬롯 매핑이면 true 입니다(사각형을 통째로 복사해도 됩니다). */
            static bool isIdentitySlotMap( const uint32 ( &arrSlot )[CanvasDrawList::Batch::kMaxTextureCount], uint32 textureCount )
            {
                for ( uint32 index = 0; index < textureCount; ++index )
                {
                    if ( arrSlot[index] != index )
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

    bool CanvasDrawList::Batch::hasSameScissor( const optional<RHILogicalRect>& scissor ) const
    {
        if ( ( _bScissor != SW_FALSE ) != scissor.has_value() )
            return false;
        return scissor.has_value() == false || Memory::compare( &_scissor, &*scissor, sizeof( RHILogicalRect ) ) == 0;
    }

    bool CanvasDrawList::Batch::hasSameScissor( const Batch& other ) const
    {
        if ( other._bScissor == SW_FALSE )
            return hasSameScissor( nullopt );
        return hasSameScissor( other._scissor );
    }

    optional<uint32> CanvasDrawList::Batch::findTexture( const CanvasTextureRef& texture ) const
    {
        for ( uint32 slot = 0; slot < _textureCount; ++slot )
        {
            if ( _arrTexture[slot].isEqual( texture ) )
                return slot;
        }
        return nullopt;
    }

    optional<uint32> CanvasDrawList::Batch::addTexture( const CanvasTextureRef& texture )
    {
        optional<uint32> slot = findTexture( texture );
        if ( slot.has_value() || _textureCount >= kMaxTextureCount )
            return slot;
        _arrTexture[_textureCount] = texture;
        return _textureCount++;
    }

    void CanvasDrawList::clear()
    {
        _listQuad.clear();
        _listBatch.clear();
        _targetSize = float2{};
    }

    void CanvasDrawList::appendDrawList( const CanvasDrawList& source, float32 opacity )
    {
        for ( const Batch& sourceBatch : source._listBatch )
        {
            if ( sourceBatch._quadCount == 0 )
                continue;
            uint32 arrSlot[Batch::kMaxTextureCount]{};
            bool   bMerged = false;
            if ( _listBatch.empty() == false && _listBatch.back().hasSameScissor( sourceBatch ) )
                bMerged = CanvasDrawListInternal::mergeTextures( _listBatch.back(), sourceBatch, arrSlot );
            if ( bMerged == false )
            {
                Batch& batch     = _listBatch.emplace_back( sourceBatch );
                batch._firstQuad = static_cast<uint32>( _listQuad.size() );
                batch._quadCount = 0;
                for ( uint32 index = 0; index < Batch::kMaxTextureCount; ++index )
                {
                    arrSlot[index] = index;
                }
            }
            // 사각형은 통째로 복사하고, 텍스처 번호가 바뀐 배치만 번호를 다시 매긴다(사각형마다 push_back 하지 않는다).
            const size_t firstNew = _listQuad.size();
            _listQuad.insert( _listQuad.end(), source._listQuad.begin() + sourceBatch._firstQuad,
                              source._listQuad.begin() + sourceBatch._firstQuad + sourceBatch._quadCount );
            if ( CanvasDrawListInternal::isIdentitySlotMap( arrSlot, sourceBatch._textureCount ) == false )
            {
                for ( size_t quadIndex = firstNew; quadIndex < _listQuad.size(); ++quadIndex )
                {
                    CanvasQuad& quad = _listQuad[quadIndex];
                    if ( quad._textureSlot != CanvasQuad::kNoTextureSlot )
                        quad._textureSlot = arrSlot[quad._textureSlot];
                }
            }
            if ( opacity != 1.0f )
            {
                for ( size_t quadIndex = firstNew; quadIndex < _listQuad.size(); ++quadIndex )
                {
                    _listQuad[quadIndex]._color._w *= opacity;
                    _listQuad[quadIndex]._borderColor._w *= opacity;
                }
            }
            _listBatch.back()._quadCount += sourceBatch._quadCount;
        }
    }

    bool CanvasDrawList::isSameContent( const CanvasDrawList& other ) const
    {
        const bool bSameCounts = _listQuad.size() == other._listQuad.size() && _listBatch.size() == other._listBatch.size();
        if ( bSameCounts == false || ( _targetSize == other._targetSize ) == false )
            return false;
        if ( _listQuad.empty() == false && Memory::compare( _listQuad.data(), other._listQuad.data(), _listQuad.size() * sizeof( CanvasQuad ) ) != 0 )
            return false;
        for ( size_t index = 0; index < _listBatch.size(); ++index )
        {
            const Batch& lhs            = _listBatch[index];
            const Batch& rhs            = other._listBatch[index];
            const bool   bBatchMismatch = lhs._firstQuad != rhs._firstQuad || lhs._quadCount != rhs._quadCount || lhs._textureCount != rhs._textureCount ||
                                          lhs.hasSameScissor( rhs ) == false;
            if ( bBatchMismatch )
                return false;
            for ( uint32 slot = 0; slot < lhs._textureCount; ++slot )
            {
                if ( lhs._arrTexture[slot].isEqual( rhs._arrTexture[slot] ) == false )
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
        _listTarget.clear();
        _listAnchor.clear();
        _listMarker.clear();
        _markerView      = CanvasMarkerView{};
        _contentRevision = 0;
        _colorVisionMode = 0;
    }
} // namespace sw
