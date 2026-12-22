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
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    hashed_string SurfaceParameterNames::makeChannel( const hashed_string& channel )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "_surface%#", channel.c_str() );
        return hashed_string( name.view() );
    }

    hashed_string SurfaceParameterNames::makeMask( const hashed_string& channel )
    {
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "_surface%#Mask", channel.c_str() );
        return hashed_string( name.view() );
    }

    hashed_string SurfaceParameterNames::makeRegion( uint32 region, uint32 chunk )
    {
        fixed_string<constant::buffer::kMax256> text;
        formatstring( text, "_surfaceRegion%#Chunk%#", region, chunk );
        return hashed_string( text.c_str() );
    }

    string SurfaceParameterNames::makeMaskTextureStem( uint64 ownerKey, uint32 part, const hashed_string& channel )
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "surface/%#/%#/%#_", ownerKey, part, channel.c_str() );
        return resultBuilder.toString();
    }
} // namespace sw

namespace sw
{
    CharacterSurfaceBinding::~CharacterSurfaceBinding()
    {
        releaseTextures();
    }

    MaterialInstance* CharacterSurfaceBinding::getOrCreateMaterialInstance( MeshComponent& mesh )
    {
        shared_ptr<MaterialInstance> instance = mesh.getMaterialInstance();
        if ( instance == nullptr )
        {
            if ( mesh.getMaterial() == nullptr )
                return nullptr;
            instance = MaterialInstance::create( mesh.getMaterial() );
            if ( instance == nullptr )
                return nullptr;
            mesh.setMaterialInstance( instance );
        }
        return instance.get(); // 메시가 쥐고 있다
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
        vector<float32>& listMax   = _listMaxScratch;
        listMax.assign( channelCount, 0.0f );
        for ( uint32 region = 0; region < state.getRegionCount(); ++region )
        {
            state.getRegionParameters( region, listValue );
            for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
            {
                listMax[channelIndex] = MathUtil::max( listMax[channelIndex], listValue[channelIndex] );
            }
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
            instance.setScalarParameter( _listChannelName[channelIndex], listMax[channelIndex] );
        }
    }

    void CharacterSurfaceBinding::makeMaskPixels( const SurfaceMask& mask, float32 maxValue, const int2& rectMin, const int2& rectMax, vector<uint8>& outListPixel )
    {
        const vector<float32>& listTexel  = mask.getTexels();
        const size_t           width      = static_cast<size_t>( rectMax._x - rectMin._x );
        const size_t           height     = static_cast<size_t>( rectMax._y - rectMin._y );
        const float32          inverseMax = maxValue > 0.0f ? 1.0f / maxValue : 0.0f;
        outListPixel.assign( width * height * 4, 0 );
        for ( size_t row = 0; row < height; ++row )
        {
            const size_t texelStart = ( static_cast<size_t>( rectMin._y ) + row ) * mask.getResolution() + static_cast<size_t>( rectMin._x );
            for ( size_t column = 0; column < width; ++column )
            {
                const size_t pixel      = ( row * width + column ) * 4;
                outListPixel[pixel + 3] = unorm8::kMaxRaw;
                if ( listTexel.empty() == false )
                    outListPixel[pixel] = unorm8::fromFloat( listTexel[texelStart + column] * inverseMax ).getRaw();
            }
        }
    }

    void CharacterSurfaceBinding::applyMasks( uint64 ownerKey, const CharacterSurfaceState& state, uint32 part, MaterialInstance& instance )
    {
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( game::findSubsystem<AssetManager>() );
        if ( pCache == nullptr )
            return;
        vector<uint8> listPixel;
        for ( const SurfaceChannelDef& channel : state.getChannels() )
        {
            const SurfaceMask* pMask = state.findMask( part, channel._name );
            if ( pMask == nullptr )
                continue;
            const uint32 resolution = pMask->getResolution();
            MaskTexture* pEntry     = nullptr;
            for ( MaskTexture& known : _listMaskTexture )
            {
                if ( known._part == part && known._channel == channel._name )
                    pEntry = &known;
            }
            if ( pEntry == nullptr )
            {
                MaskTexture created;
                created._path      = pCache->makeUniqueCPUTexturePath( SurfaceParameterNames::makeMaskTextureStem( ownerKey, part, channel._name ) );
                created._channel   = channel._name;
                created._parameter = SurfaceParameterNames::makeMask( channel._name );
                created._part      = part;
                const int32 size   = static_cast<int32>( resolution );
                makeMaskPixels( *pMask, channel._maxValue, int2{}, int2{ size, size }, listPixel );
                if ( pCache->createCPUTexture( created._path, resolution, resolution, listPixel ) == false )
                {
                    SW_LOG_ERROR_ID( "CharacterSurfaceBinding.SurfaceMaskTextureCould", "Surface mask texture '%#' could not be created (the path is taken or the size is wrong)", created._path.c_str() );
                    continue;
                }
                created._revision = pMask->getRevision();
                _listMaskTexture.push_back( std::move( created ) );
                pEntry = &_listMaskTexture.back();
            }
            else if ( pEntry->_revision != pMask->getRevision() )
            {
                // 마스크는 `releaseTextures` 뒤에만 다시 초기화되므로, 텍스처를 만든 뒤 바뀐 셀은 모두 칠한 사각형 안이다
                const int2& rectMin = pMask->getPaintedMin();
                const int2& rectMax = pMask->getPaintedMax();
                makeMaskPixels( *pMask, channel._maxValue, rectMin, rectMax, listPixel );
                pCache->requestRegionUpdate( pEntry->_path, static_cast<uint32>( rectMin._x ), static_cast<uint32>( rectMin._y ), static_cast<uint32>( rectMax._x - rectMin._x ),
                                             static_cast<uint32>( rectMax._y - rectMin._y ), listPixel );
                pEntry->_revision = pMask->getRevision();
            }
            instance.setTextureParameter( pEntry->_parameter, pEntry->_path );
        }
    }

    void CharacterSurfaceBinding::releaseTextures()
    {
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( game::findSubsystem<AssetManager>() ); // 에셋 서비스가 먼저 내려갔으면(종료) 놓을 것이 없다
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
