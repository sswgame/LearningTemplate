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
        /** @brief 표면 상태가 머티리얼에 올라갈 때 쓰는 이름 규칙입니다(전부 static). 머티리얼 에셋이 같은 이름을 선언한다. */
        struct SurfaceParameterNames
        {
            /** @brief 영역 벡터 하나에 묶는 채널 수입니다(float4). */
            static constexpr uint32 kChannelsPerVector = 4;

            /** @brief 채널 스칼라(모든 영역의 최댓값) 이름 `_surface<채널>` 입니다. */
            static hashed_string makeChannel( const hashed_string& channel );
            /** @brief 마스크 텍스처 파라미터 이름 `_surfaceMask<장>` 입니다. */
            static hashed_string makeMaskPack( uint32 pack );
            /** @brief 영역 벡터 이름 `_surfaceRegion<영역>Chunk<덩어리>` 입니다. */
            static hashed_string makeRegion( uint32 region, uint32 chunk );
            /** @brief 마스크 텍스처 경로의 앞부분(`surface/<주인>/<부위>/mask<장>_`)입니다.번호는 텍스처 캐시가 붙인다(`TextureCache::makeUniqueCPUTexturePath` — 놓인 경로를 다시 쓰지 않는다). 주인 id 만으로 지으면 id 를 다시 쓰는 범위(엔진 없이 선 매니저 · 다음 체인 단계)에서 앞 텍스처와 경로가 겹쳤다. */
            static string makeMaskTextureStem( uint64 ownerKey, uint32 part, uint32 pack );
        };
    } // namespace

    hashed_string SurfaceParameterNames::makeChannel( const hashed_string& channel )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "_surface%#", channel.c_str() );
        return hashed_string( name.view() );
    }

    hashed_string SurfaceParameterNames::makeMaskPack( uint32 pack )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "_surfaceMask%#", pack );
        return hashed_string( name.view() );
    }

    hashed_string SurfaceParameterNames::makeRegion( uint32 region, uint32 chunk )
    {
        fixed_string<constant::buffer::kMax256> text;
        formatstring( text, "_surfaceRegion%#Chunk%#", region, chunk );
        return hashed_string( text.c_str() );
    }

    string SurfaceParameterNames::makeMaskTextureStem( uint64 ownerKey, uint32 part, uint32 pack )
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "surface/%#/%#/mask%#_", ownerKey, part, pack );
        return resultBuilder.toString();
    }

    CharacterSurfaceBinding::~CharacterSurfaceBinding()
    {
        releaseTextures();
    }

    void CharacterSurfaceBinding::populateParameterNames( const vector<SurfaceChannelDef>& listChannel, uint32 regionCount, uint32 chunkCount )
    {
        bool bSameChannels = _listChannelSource.size() == listChannel.size();
        for ( size_t channelIndex = 0; bSameChannels && channelIndex < listChannel.size(); ++channelIndex )
        {
            bSameChannels = _listChannelSource[channelIndex] == listChannel[channelIndex]._name;
        }
        if ( bSameChannels == false )
        {
            _listChannelSource.clear();
            _listChannelName.clear();
            for ( const SurfaceChannelDef& channel : listChannel )
            {
                _listChannelSource.push_back( channel._name );
                _listChannelName.push_back( SurfaceParameterNames::makeChannel( channel._name ) );
            }
        }
        if ( _regionChunkCount == chunkCount && _listRegionName.size() == static_cast<size_t>( regionCount ) * chunkCount )
            return;
        _regionChunkCount = chunkCount;
        _listRegionName.clear();
        for ( uint32 region = 0; region < regionCount; ++region )
        {
            for ( uint32 chunk = 0; chunk < chunkCount; ++chunk )
            {
                _listRegionName.push_back( SurfaceParameterNames::makeRegion( region, chunk ) );
            }
        }
    }

    void CharacterSurfaceBinding::applyValues( const CharacterSurfaceState& state, MaterialInstance& instance )
    {
        const vector<SurfaceChannelDef>& listChannel  = state.getChannels();
        const uint32                     channelCount = static_cast<uint32>( listChannel.size() );
        const uint32                     chunkCount   = ( channelCount + SurfaceParameterNames::kChannelsPerVector - 1 ) / SurfaceParameterNames::kChannelsPerVector;
        populateParameterNames( listChannel, state.getRegionCount(), chunkCount );
        vector<float32>& listValue = _listValueScratch;
        for ( uint32 region = 0; region < state.getRegionCount(); ++region )
        {
            state.getRegionParameters( region, listValue );
            // 영역 벡터는 채널 순서로 네 개씩 묶는다.
            for ( uint32 chunk = 0; chunk < chunkCount; ++chunk )
            {
                float32 arrComponent[SurfaceParameterNames::kChannelsPerVector] = {};
                for ( uint32 lane = 0; lane < SurfaceParameterNames::kChannelsPerVector; ++lane )
                {
                    const uint32 channelIndex = chunk * SurfaceParameterNames::kChannelsPerVector + lane;
                    arrComponent[lane]        = channelIndex < channelCount ? listValue[channelIndex] : 0.0f;
                }
                instance.setVectorParameter( _listRegionName[static_cast<size_t>( region ) * chunkCount + chunk], float4{ arrComponent[0], arrComponent[1], arrComponent[2], arrComponent[3] } );
            }
        }
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            // 도장만 있는 값(영역 없이 칠한 탄착 · 체액)도 셰이더의 문이 열리게 마스크 최댓값까지 센다
            instance.setScalarParameter( _listChannelName[channelIndex], state.computeMaxValue( listChannel[channelIndex]._name ) );
        }
    }

    void CharacterSurfaceBinding::makeMaskPixels( const MaskSlot ( &arrSlot )[SurfaceChannelDef::kMaskSlotsPerTexture], uint32 resolution, const int2& rectMin, const int2& rectMax,
                                                  vector<uint8>& outListPixel )
    {
        constexpr uint32 kSlotCount = SurfaceChannelDef::kMaskSlotsPerTexture;
        const size_t     width      = static_cast<size_t>( rectMax._x - rectMin._x );
        const size_t     height     = static_cast<size_t>( rectMax._y - rectMin._y );
        outListPixel.assign( width * height * kSlotCount, 0 );
        for ( uint32 slot = 0; slot < kSlotCount; ++slot )
        {
            if ( arrSlot[slot]._pMask == nullptr || arrSlot[slot]._maxValue <= 0.0f )
                continue;
            const vector<float32>& listTexel  = arrSlot[slot]._pMask->getTexels();
            const float32          inverseMax = 1.0f / arrSlot[slot]._maxValue;
            for ( size_t row = 0; row < height; ++row )
            {
                const size_t texelStart = ( static_cast<size_t>( rectMin._y ) + row ) * resolution + static_cast<size_t>( rectMin._x );
                for ( size_t column = 0; column < width; ++column )
                {
                    const float32 painted                                      = listTexel.empty() ? 0.0f : listTexel[texelStart + column];
                    outListPixel[( row * width + column ) * kSlotCount + slot] = unorm8::fromFloat( MathUtil::max( painted, arrSlot[slot]._floor ) * inverseMax ).getRaw();
                }
            }
        }
    }

    void CharacterSurfaceBinding::applyMasks( uint64 ownerKey, const CharacterSurfaceState& state, uint32 part, MaterialInstance& instance )
    {
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( GameInstanceSubsystem::findSubsystem<AssetManager>() );
        if ( pCache == nullptr )
            return;
        vector<uint8> listPixel;
        for ( uint32 pack = 0; pack < SurfaceChannelDef::kMaskTextureCount; ++pack )
        {
            MaskSlot arrSlot[SurfaceChannelDef::kMaskSlotsPerTexture];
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
                MaskSlot& slot = arrSlot[channel._maskSlot % SurfaceChannelDef::kMaskSlotsPerTexture];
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
            for ( MaskTexture& known : _listMaskTexture )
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
                created._path      = pCache->makeUniqueCPUTexturePath( SurfaceParameterNames::makeMaskTextureStem( ownerKey, part, pack ) );
                created._parameter = SurfaceParameterNames::makeMaskPack( pack );
                created._part      = part;
                created._pack      = pack;
                created._revision  = revision;
                for ( uint32 slot = 0; slot < SurfaceChannelDef::kMaskSlotsPerTexture; ++slot )
                {
                    created._arrFloor[slot] = arrSlot[slot]._floor;
                }
                makeMaskPixels( arrSlot, resolution, int2{}, int2{ size, size }, listPixel );
                if ( pCache->createCPUTexture( created._path, resolution, resolution, listPixel ) == false )
                {
                    SW_LOG_ERROR_ID( "CharacterSurfaceBinding.SurfaceMaskTextureCould", "Surface mask texture '%#' could not be created (the path is taken or the size is wrong)", created._path.c_str() );
                    continue;
                }
                _listMaskTexture.push_back( std::move( created ) );
                pEntry = &_listMaskTexture.back();
            }
            else
            {
                bool bFloorChanged = false;
                for ( uint32 slot = 0; slot < SurfaceChannelDef::kMaskSlotsPerTexture; ++slot )
                {
                    bFloorChanged           = bFloorChanged || pEntry->_arrFloor[slot] != arrSlot[slot]._floor;
                    pEntry->_arrFloor[slot] = arrSlot[slot]._floor;
                }
                if ( bFloorChanged || pEntry->_revision != revision )
                {
                    // 마스크는 `releaseTextures` 뒤에만 다시 초기화되므로, 바닥이 그대로면 바뀐 셀은 모두 칠한 사각형 안이다
                    const int2 rectMin = bFloorChanged ? int2{} : paintedMin;
                    const int2 rectMax = bFloorChanged ? int2{ size, size } : paintedMax;
                    if ( rectMax._x > rectMin._x && rectMax._y > rectMin._y )
                    {
                        makeMaskPixels( arrSlot, resolution, rectMin, rectMax, listPixel );
                        pCache->requestRegionUpdate( pEntry->_path, static_cast<uint32>( rectMin._x ), static_cast<uint32>( rectMin._y ), static_cast<uint32>( rectMax._x - rectMin._x ),
                                                     static_cast<uint32>( rectMax._y - rectMin._y ), listPixel );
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
            for ( const MaskTexture& texture : _listMaskTexture )
            {
                pCache->releaseCPUTexture( texture._path );
            }
        }
        _listMaskTexture.clear();
    }
} // namespace sw
