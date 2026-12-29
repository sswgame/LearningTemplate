#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterSurfaceBinding.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /** @struct CharacterSurfaceBindingInternal @brief 이 .cpp 만 쓰는 함수입니다. */
        struct CharacterSurfaceBindingInternal
        {
            /** @brief 채널 스칼라(모든 영역의 최댓값) 이름 `_surface<채널>` 입니다. */
            static hashed_string makeChannel( const hashed_string& channel )
            {
                StringBuilder<constant::buffer::kMax128> name;
                name.appendFormat( "_surface%#", channel.c_str() );
                return hashed_string( name.view() );
            }

            /** @brief 마스크 텍스처 파라미터 이름 `_surfaceMask<장>` 입니다. */
            static hashed_string makeMaskPack( uint32 pack )
            {
                StringBuilder<constant::buffer::kMax128> name;
                name.appendFormat( "_surfaceMask%#", pack );
                return hashed_string( name.view() );
            }

            /** @brief 영역 벡터 이름 `_surfaceRegion<영역>Chunk<덩어리>` 입니다. */
            static hashed_string makeRegion( uint32 region, uint32 chunk )
            {
                fixed_string<constant::buffer::kMax256> text;
                formatstring( text, "_surfaceRegion%#Chunk%#", region, chunk );
                return hashed_string( text.c_str() );
            }

            /** @brief 마스크 텍스처 경로의 앞부분(`surface/<주인>/<부위>/mask<장>_`)입니다.번호는 텍스처 캐시가 붙인다(`TextureCache::makeUniqueCPUTexturePath` — 놓인 경로를 다시 쓰지 않는다). 주인 id 만으로 지으면 id 를 다시 쓰는 범위(엔진 없이 선 매니저 · 다음 체인 단계)에서 앞 텍스처와 경로가 겹쳤다. */
            static string makeMaskTextureStem( uint64 ownerKey, uint32 part, uint32 pack )
            {
                StringBuilder<constant::buffer::kMax256> resultBuilder;
                resultBuilder.appendFormat( "surface/%#/%#/mask%#_", ownerKey, part, pack );
                return resultBuilder.toString();
            }
        };
    } // namespace

    CharacterSurfaceBinding::~CharacterSurfaceBinding()
    {
        releaseTextures();
    }

    void CharacterSurfaceBinding::populateParameterNames( const vector<SurfaceChannelDef>& channels, uint32 regionCount, uint32 chunkCount )
    {
        bool bSameChannels = _channelSources.size() == channels.size();
        for ( size_t channelIndex = 0; bSameChannels && channelIndex < channels.size(); ++channelIndex )
        {
            bSameChannels = _channelSources[channelIndex] == channels[channelIndex]._name;
        }
        if ( bSameChannels == false )
        {
            _channelSources.clear();
            _channelNames.clear();
            for ( const SurfaceChannelDef& channel : channels )
            {
                _channelSources.push_back( channel._name );
                _channelNames.push_back( CharacterSurfaceBindingInternal::makeChannel( channel._name ) );
            }
        }
        if ( _regionChunkCount == chunkCount && _regionNames.size() == static_cast<size_t>( regionCount ) * chunkCount )
            return;
        _regionChunkCount = chunkCount;
        _regionNames.clear();
        for ( uint32 region = 0; region < regionCount; ++region )
        {
            for ( uint32 chunk = 0; chunk < chunkCount; ++chunk )
            {
                _regionNames.push_back( CharacterSurfaceBindingInternal::makeRegion( region, chunk ) );
            }
        }
    }

    void CharacterSurfaceBinding::applyValues( const CharacterSurfaceState& state, MaterialInstance& instance )
    {
        const vector<SurfaceChannelDef>& channels     = state.getChannels();
        const uint32                     channelCount = static_cast<uint32>( channels.size() );
        const uint32                     chunkCount   = ( channelCount + SurfaceParameterNames::kChannelsPerVector - 1 ) / SurfaceParameterNames::kChannelsPerVector;
        populateParameterNames( channels, state.getRegionCount(), chunkCount );
        vector<float32>& values = _valueScratchList;
        for ( uint32 region = 0; region < state.getRegionCount(); ++region )
        {
            state.getRegionParameters( region, values );
            // 영역 벡터는 채널 순서로 네 개씩 묶는다.
            for ( uint32 chunk = 0; chunk < chunkCount; ++chunk )
            {
                float32 components[SurfaceParameterNames::kChannelsPerVector] = {};
                for ( uint32 lane = 0; lane < SurfaceParameterNames::kChannelsPerVector; ++lane )
                {
                    const uint32 channelIndex = chunk * SurfaceParameterNames::kChannelsPerVector + lane;
                    components[lane]          = channelIndex < channelCount ? values[channelIndex] : 0.0f;
                }
                instance.setVectorParameter( _regionNames[static_cast<size_t>( region ) * chunkCount + chunk], float4{ components[0], components[1], components[2], components[3] } );
            }
        }
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            // 도장만 있는 값(영역 없이 칠한 탄착 · 체액)도 셰이더의 문이 열리게 마스크 최댓값까지 센다
            instance.setScalarParameter( _channelNames[channelIndex], state.computeMaxValue( channels[channelIndex]._name ) );
        }
    }

    void CharacterSurfaceBinding::makeMaskPixels( const MaskSlot ( &slots )[SurfaceChannelDef::kMaskSlotsPerTexture], uint32 resolution, const int2& rectMin, const int2& rectMax,
                                                  vector<uint8>& outPixels )
    {
        constexpr uint32 kSlotCount = SurfaceChannelDef::kMaskSlotsPerTexture;
        const size_t     width      = static_cast<size_t>( rectMax._x - rectMin._x );
        const size_t     height     = static_cast<size_t>( rectMax._y - rectMin._y );
        outPixels.assign( width * height * kSlotCount, 0 );
        for ( uint32 slot = 0; slot < kSlotCount; ++slot )
        {
            if ( slots[slot]._pMask == nullptr || slots[slot]._maxValue <= 0.0f )
                continue;
            const vector<float32>& texels     = slots[slot]._pMask->getTexels();
            const float32          inverseMax = 1.0f / slots[slot]._maxValue;
            for ( size_t row = 0; row < height; ++row )
            {
                const size_t texelStart = ( static_cast<size_t>( rectMin._y ) + row ) * resolution + static_cast<size_t>( rectMin._x );
                for ( size_t column = 0; column < width; ++column )
                {
                    const float32 painted                                   = texels.empty() ? 0.0f : texels[texelStart + column];
                    outPixels[( row * width + column ) * kSlotCount + slot] = unorm8::fromFloat( MathUtil::max( painted, slots[slot]._floor ) * inverseMax ).getRaw();
                }
            }
        }
    }

    void CharacterSurfaceBinding::applyMasks( uint64 ownerKey, const CharacterSurfaceState& state, uint32 part, MaterialInstance& instance )
    {
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( GameInstanceSubsystem::findSubsystem<AssetManager>() );
        if ( pCache == nullptr )
            return;
        vector<uint8> pixels;
        for ( uint32 pack = 0; pack < SurfaceChannelDef::kMaskTextureCount; ++pack )
        {
            MaskSlot slots[SurfaceChannelDef::kMaskSlotsPerTexture];
            uint32   resolution = 0;
            uint64   revision   = 0;
            int2     paintedMin{};
            int2     paintedMax{};
            bool     bUsed = false;
            for ( const SurfaceChannelDef& channel : state.getChannels() )
            {
                const SurfaceMask* pMask = state.findMask( part, channel._name );
                if ( pMask == nullptr || channel._maskSlot / SurfaceChannelDef::kMaskSlotsPerTexture != pack )
                    continue;
                MaskSlot& slot = slots[channel._maskSlot % SurfaceChannelDef::kMaskSlotsPerTexture];
                slot           = MaskSlot{ pMask, channel._maxValue, state.computeFloorValue( channel._name ) };
                resolution     = pMask->getResolution();
                revision += pMask->getRevision();
                // 다른 부품에만 칠했어도 만든다 — 스칼라는 몸 하나라, 안 건 텍스처(흰색)는 부품 전체를 덮는다
                bUsed = bUsed || state.computeMaxValue( channel._name ) > 0.0f;
                if ( pMask->getPaintedMax()._x == 0 )
                    continue;
                const bool bFirst = paintedMax._x == 0;
                paintedMin        = bFirst ? pMask->getPaintedMin()
                                           : int2{ MathUtil::min( paintedMin._x, pMask->getPaintedMin()._x ), MathUtil::min( paintedMin._y, pMask->getPaintedMin()._y ) };
                paintedMax        = int2{ MathUtil::max( paintedMax._x, pMask->getPaintedMax()._x ), MathUtil::max( paintedMax._y, pMask->getPaintedMax()._y ) };
            }
            if ( resolution == 0 )
                continue;
            MaskTexture* pEntry = nullptr;
            for ( MaskTexture& known : _maskTextures )
            {
                if ( known._part == part && known._pack == pack )
                    pEntry = &known;
            }
            const int32 size = static_cast<int32>( resolution );
            if ( pEntry == nullptr )
            {
                if ( bUsed == false )
                    continue;
                MaskTexture created;
                created._path      = pCache->makeUniqueCPUTexturePath( CharacterSurfaceBindingInternal::makeMaskTextureStem( ownerKey, part, pack ) );
                created._parameter = CharacterSurfaceBindingInternal::makeMaskPack( pack );
                created._part      = part;
                created._pack      = pack;
                created._revision  = revision;
                for ( uint32 slot = 0; slot < SurfaceChannelDef::kMaskSlotsPerTexture; ++slot )
                {
                    created._floors[slot] = slots[slot]._floor;
                }
                makeMaskPixels( slots, resolution, int2{}, int2{ size, size }, pixels );
                if ( pCache->createCPUTexture( created._path, resolution, resolution, pixels ) == false )
                {
                    SW_LOG_ERROR_ID( "CharacterSurfaceBinding.SurfaceMaskTextureCould", "Surface mask texture '%#' could not be created (the path is taken or the size is wrong)", created._path.c_str() );
                    continue;
                }
                _maskTextures.push_back( std::move( created ) );
                pEntry = &_maskTextures.back();
            }
            else
            {
                bool bFloorChanged = false;
                for ( uint32 slot = 0; slot < SurfaceChannelDef::kMaskSlotsPerTexture; ++slot )
                {
                    bFloorChanged         = bFloorChanged || pEntry->_floors[slot] != slots[slot]._floor;
                    pEntry->_floors[slot] = slots[slot]._floor;
                }
                if ( bFloorChanged || pEntry->_revision != revision )
                {
                    // 마스크는 `releaseTextures` 뒤에만 다시 초기화되므로, 바닥이 그대로면 바뀐 셀은 모두 칠한 사각형 안이다
                    const int2 rectMin = bFloorChanged ? int2{} : paintedMin;
                    const int2 rectMax = bFloorChanged ? int2{ size, size } : paintedMax;
                    if ( rectMax._x > rectMin._x && rectMax._y > rectMin._y )
                    {
                        makeMaskPixels( slots, resolution, rectMin, rectMax, pixels );
                        pCache->requestRegionUpdate( pEntry->_path, static_cast<uint32>( rectMin._x ), static_cast<uint32>( rectMin._y ), static_cast<uint32>( rectMax._x - rectMin._x ),
                                                     static_cast<uint32>( rectMax._y - rectMin._y ), pixels );
                    }
                    pEntry->_revision = revision;
                }
            }
            instance.setTextureParameter( pEntry->_parameter, pEntry->_path );
        }
    }

    void CharacterSurfaceBinding::releaseTextures()
    {
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( GameInstanceSubsystem::findSubsystem<AssetManager>() ); // 에셋 서비스가 먼저 내려갔으면(종료) 놓을 것이 없다
        if ( pCache != nullptr )
        {
            for ( const MaskTexture& texture : _maskTextures )
            {
                pCache->releaseCPUTexture( texture._path );
            }
        }
        _maskTextures.clear();
    }
} // namespace sw
