#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/SkinLayerBakeBinding.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/BitUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/SkinLayerCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

namespace sw
{
    // 섞기 번호와 격자 범위는 층 값 그대로 굽기 셰이더로 간다 — 셰이더 정의(binding_slots.hlsli SW_LAYER_BAKE_*)와 어긋나면 여기서 컴파일이 멈춘다.
    static_assert( static_cast<uint32>( SkinLayerBlend::Normal ) == TextureLayerBakeConstants::kBlendNormal && static_cast<uint32>( SkinLayerBlend::Multiply ) == TextureLayerBakeConstants::kBlendMultiply &&
                   static_cast<uint32>( SkinLayerBlend::Overlay ) == TextureLayerBakeConstants::kBlendOverlay );
    static_assert( SkinLayerValue::kMinScale == TextureLayerBakeConstants::kMinScale && SkinLayerValue::kMaxScale == TextureLayerBakeConstants::kMaxScale &&
                   SkinLayerValue::kMaxRotation == TextureLayerBakeConstants::kMaxRotation );

    namespace
    {
        struct SkinLayerBakeBindingInternal
        {
            static constexpr uint64 kOwnerPathSalt = 0x534B4E4C4F574E52ull; ///< 번짐 굽기의 결과 경로를 주인마다 가르는 섞음 값("SKNLOWNR")

            static uint64 combineFloat( uint64 seed, float32 value ) { return Hash::compute<HashAlgorithm::Local>( seed, static_cast<uint64>( BitUtil::floatToBits( value ) ) ); }

            static uint64 combineFloat4( uint64 seed, const float4& value )
            {
                seed = combineFloat( seed, value._x );
                seed = combineFloat( seed, value._y );
                seed = combineFloat( seed, value._z );
                return combineFloat( seed, value._w );
            }

            /** @brief 해석한 층 하나를 굽기 층 값으로 옮깁니다(번짐 경로는 부르는 쪽이 채운다). */
            static TextureLayerBakeLayer makeBakeLayer( const ResolvedSkinLayer& resolved )
            {
                TextureLayerBakeLayer layer{};
                layer._mask            = string( resolved._mask.c_str() );
                const float4 linear    = resolved._value._color.toLinear(); // 굽기 타깃은 선형이다
                layer._color           = float4{ linear._x, linear._y, linear._z, linear._w * resolved._value._opacity };
                layer._offset          = resolved._value._offset;
                layer._scale           = resolved._value._scale;
                layer._rotationRadians = resolved._value._rotation.radians();
                layer._regionMin       = resolved._regionMin;
                layer._regionMax       = resolved._regionMax;
                layer._roughness       = resolved._roughness;
                layer._roughnessWeight = resolved._roughnessWeight;
                layer._metallic        = resolved._metallic;
                layer._metallicWeight  = resolved._metallicWeight;
                layer._blend           = static_cast<uint8>( resolved._blend );
                layer._bPlaced         = resolved._bPlaceable;
                layer._bMirror         = resolved._bPlaceable == SW_TRUE ? resolved._value._bMirror : SW_FALSE;
                return layer;
            }
        };
    } // namespace

    SkinLayerBakeBinding::~SkinLayerBakeBinding()
    {
        release( nullptr );
    }

    uint64 SkinLayerBakeBinding::computeStackKey( vector_reference<const ResolvedSkinLayer> listLayer, vector_reference<const uint32> listSmearRevision, string_view basePath, uint32 resolution, uint64 ownerKey )
    {
        using Internal = SkinLayerBakeBindingInternal;
        uint64 key     = Hash::compute<HashAlgorithm::Local>( Hash::compute( basePath, TextCase::IgnoreCase ), static_cast<uint64>( resolution ) ); // 경로 · 마스크는 64 비트 해시 — 32 비트 이름 해시면 다른 굽기가 같은 키를 쓴다
        bool   bSmear  = false;
        for ( size_t index = 0; index < listLayer.size(); ++index )
        {
            const ResolvedSkinLayer& layer = listLayer[index];
            SkinLayerValue           value = layer._value;
            value.quantize(); // 전송 정밀도 안의 차이는 같은 굽기다
            key                        = Hash::compute<HashAlgorithm::Local>( key, Hash::compute( layer._mask.view(), TextCase::IgnoreCase ) );
            key                        = Internal::combineFloat4( key, value._color.toEncoded() );
            key                        = Internal::combineFloat4( key, float4{ value._offset._x, value._offset._y, value._scale._x, value._scale._y } );
            key                        = Internal::combineFloat4( key, float4{ value._opacity, value._rotation.radians(), static_cast<float32>( value._bMirror ), static_cast<float32>( layer._bPlaceable ) } );
            key                        = Internal::combineFloat4( key, float4{ layer._regionMin._x, layer._regionMin._y, layer._regionMax._x, layer._regionMax._y } );
            key                        = Internal::combineFloat4( key, float4{ layer._roughness, layer._roughnessWeight, layer._metallic, layer._metallicWeight } );
            key                        = Hash::compute<HashAlgorithm::Local>( key, static_cast<uint64>( layer._blend ) );
            const uint32 smearRevision = index < listSmearRevision.size() ? listSmearRevision[index] : 0u;
            key                        = Hash::compute<HashAlgorithm::Local>( key, static_cast<uint64>( smearRevision ) );
            bSmear                     = bSmear || smearRevision != 0u;
        }
        // 번짐은 캐릭터마다의 일시 상태다 — 번호가 같아도 다른 캐릭터의 번짐과 내용이 다르다.
        return bSmear ? Hash::compute<HashAlgorithm::Local>( key, ownerKey ) : key;
    }

    string SkinLayerBakeBinding::makeTargetPath( uint64 stackKey, string_view name )
    {
        StringBuilder<constant::buffer::kMax256> pathBuilder;
        pathBuilder.appendFormat( "%#skinlayer/%#_%#", TextureCache::kRenderTargetPrefix, stackKey, name );
        return pathBuilder.toString();
    }

    uint32 SkinLayerBakeBinding::syncSmearTexture( TextureCache& cache, uint64 ownerKey, uint32 layerIndex, const SkinLayerSmearState& smear )
    {
        if ( smear.isClean() || smear.getResolution() == 0 )
            return 0;
        if ( _listSmearTexture.size() <= layerIndex )
            _listSmearTexture.resize( layerIndex + 1u );
        SmearTexture& texture    = _listSmearTexture[layerIndex];
        const uint32  resolution = smear.getResolution();
        if ( texture._path.empty() )
        {
            StringBuilder<constant::buffer::kMax256> stemBuilder;
            stemBuilder.appendFormat( "skinsmear/%#/%#_", ownerKey, layerIndex );
            vector<uint8> listPixel;
            smear.makeTexturePixels( TextureLayerBakeConstants::kSmearOffsetRange, listPixel );
            const string path = cache.makeUniqueCPUTexturePath( stemBuilder.view() );
            if ( cache.createCPUTexture( path, resolution, resolution, std::move( listPixel ) ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "SkinLayerBake.SmearTexture", "Skin smear texture '%#' could not be created (the path is taken or the size is wrong) - that layer bakes without smear", path.c_str() );
                return 0;
            }
            texture._path     = path;
            texture._load     = cache.request( path, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
            texture._revision = smear.getRevision();
        }
        else if ( texture._revision != smear.getRevision() )
        {
            vector<uint8> listPixel;
            smear.makeTexturePixels( TextureLayerBakeConstants::kSmearOffsetRange, listPixel );
            cache.requestRegionUpdate( texture._path, 0, 0, resolution, resolution, std::move( listPixel ) );
            texture._revision = smear.getRevision();
        }
        return texture._revision;
    }

    uint64 SkinLayerBakeBinding::findResultHandle( const BakeSet& set )
    {
        if ( set._listHandle.empty() || set._listHandle.front().isReady() == false )
            return 0;
        return set._listHandle.front().getOperation()->getResidentIdentity(); // 올라간 텍스처의 번호 — 게임은 RHI · Texture2D 를 모르고 같은지만 본다
    }

    bool SkinLayerBakeBinding::isEveryInputReady( const BakeSet& set )
    {
        bool bReady = true;
        for ( const TextureHandle& handle : set._listHandle )
        {
            if ( handle.hasFailed() )
            {
                SW_LOG_ERROR_ONCE_FOR_ID( "SkinLayerBake.InputFailed", handle.getPath(), "Skin layer bake input '%#' could not be loaded (%#) - the skin layers are not baked",
                                          handle.getPath().c_str(), handle.getError().c_str() );
            }
            bReady = bReady && handle.isReady();
        }
        return bReady;
    }

    void SkinLayerBakeBinding::apply( uint64 ownerKey, uint32 resolvedSerial, vector_reference<const ResolvedSkinLayer> listLayer, vector_reference<const SkinLayerSmearState> listSmear, uint32 resolution, MaterialInstance& instance )
    {
        using Internal       = SkinLayerBakeBindingInternal;
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( game::findSubsystem<AssetManager>() );
        if ( pCache == nullptr )
            return;
        if ( listLayer.empty() )
        {
            release( &instance );
            return;
        }
        const Material*         pParent   = instance.getParent();
        const MaterialProperty* pBaseProp = pParent != nullptr ? pParent->findProperty( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::AlbedoMap ) ) : nullptr;
        const bool              bNoBase   = pBaseProp == nullptr || pBaseProp->_assetPath.empty();
        if ( bNoBase || resolution == 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "SkinLayerBake.NoBase", "The body material has no '%#' texture (or the bake resolution is 0) - skin layers have nothing to bake onto",
                                  MaterialStandardPropertyInfo::getName( MaterialStandardProperty::AlbedoMap ) );
            return;
        }
        // 매 틱 부른다(`CharacterAppearanceComponent::applySkinLayers`) — 경로는 머티리얼의 것을 빌리고 번짐 번호 목록은 칸을 다시 써 틱마다 할당하지 않는다.
        const string& basePath = pBaseProp->_assetPath;
        _listSmearRevision.assign( listLayer.size(), 0u );
        vector<uint32>& listSmearRevision = _listSmearRevision;
        for ( uint32 index = 0; index < listLayer.size() && index < listSmear.size(); ++index )
        {
            listSmearRevision[index] = syncSmearTexture( *pCache, ownerKey, index, listSmear[index] );
        }
        KeyCache&  cache    = _keyCache;
        const bool bKeyHeld = cache._bValid == SW_TRUE && cache._resolvedSerial == resolvedSerial && cache._ownerKey == ownerKey && cache._resolution == resolution && cache._basePath == basePath && cache._listSmearRevision == listSmearRevision;
        if ( bKeyHeld == false )
        {
            cache._key               = computeStackKey( listLayer, listSmearRevision, basePath, resolution, ownerKey );
            cache._ownerKey          = ownerKey;
            cache._resolvedSerial    = resolvedSerial;
            cache._resolution        = resolution;
            cache._basePath          = basePath;
            cache._listSmearRevision = listSmearRevision;
            cache._bValid            = SW_TRUE;
        }
        const uint64 key = cache._key;

        // 1) 맡긴 굽기가 그려졌으면 머티리얼을 새 결과로 바꾼다 — 그 전에는 옛 결과를 그린다.
        const bool bPendingSubmitted = _pending._key != 0 && _pending._bSubmitted == SW_TRUE;
        if ( bPendingSubmitted && pCache->wasLayerBakedAfter( _pending._albedoPath, _pending._submitSerial ) )
        {
            instance.setTextureParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::AlbedoMap ), _pending._albedoPath );
            instance.setTextureParameter( hashed_string( kSurfaceParameter ), _pending._surfacePath );
            _applied = std::move( _pending ); // 옛 결과의 핸들은 여기서 놓인다(다른 캐릭터가 쥐지 않았으면 해제)
            _pending = BakeSet{};
        }
        // 2) 디바이스 교체로 결과가 다시 만들어졌으면(내용이 비었다) 같은 요청으로 다시 굽는다.
        const uint64 appliedHandle = findResultHandle( _applied );
        const bool   bHasApplied   = _applied._key != 0 && appliedHandle != 0;
        if ( bHasApplied && appliedHandle != _applied._bakedHandle )
        {
            pCache->requestLayerBake( _applied._request );
            _applied._bakedHandle = appliedHandle;
        }
        // 3) 열쇠가 바뀌었으면 새 굽기를 준비한다(돌아온 열쇠면 기다리던 것을 버린다).
        if ( key == _applied._key )
        {
            _pending = BakeSet{};
        }
        else if ( key != _pending._key )
        {
            // 번짐이 있으면 주인마다 한 벌을 계속 다시 굽는다(우는 동안 프레임마다 새 타깃을 만들지 않게), 없으면 열쇠마다 한 벌을 캐릭터끼리 나눈다.
            const bool   bSmear  = ContainerUtil::containsIf( listSmearRevision, []( uint32 revision )
            { return revision != 0u; } );
            const uint64 pathKey = bSmear ? Hash::compute<HashAlgorithm::Local>( ownerKey, Internal::kOwnerPathSalt ) : key;
            BakeSet      set{};
            set._key                     = key;
            set._albedoPath              = makeTargetPath( pathKey, "albedo" );
            set._surfacePath             = makeTargetPath( pathKey, "surface" );
            set._request._base           = basePath;
            set._request._albedoTarget   = set._albedoPath;
            set._request._surfaceTarget  = set._surfacePath;
            set._request._albedoScratch  = makeTargetPath( resolution, "scratch_albedo" ); // 작업 타깃은 같은 크기끼리 나눈다(렌더 스레드가 차례로 굽는다)
            set._request._surfaceScratch = makeTargetPath( resolution, "scratch_surface" );
            const string arrTarget[]     = { set._albedoPath, set._surfacePath, set._request._albedoScratch, set._request._surfaceScratch };
            for ( const string& target : arrTarget )
            {
                pCache->getRenderTargetDeclarationSink().declareRenderTarget( target, resolution, resolution, RenderTargetColorSpace::Linear ); // 머티리얼이 선형으로 샘플하는 굽기 결과
                set._listHandle.push_back( pCache->request( target, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream ) );        // 결과가 맨 앞이다(`findResultHandle`)
            }
            set._listHandle.push_back( pCache->request( basePath, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream ) );
            for ( uint32 index = 0; index < listLayer.size(); ++index )
            {
                TextureLayerBakeLayer layer = Internal::makeBakeLayer( listLayer[index] );
                if ( listSmearRevision[index] != 0u )
                    layer._smear = _listSmearTexture[index]._path; // 핸들은 번짐 텍스처가 쥔다
                set._listHandle.push_back( pCache->request( layer._mask, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream ) );
                set._request._listLayer.push_back( std::move( layer ) );
            }
            _pending = std::move( set );
        }
        // 4) 입력이 모두 준비되면 맡긴다(렌더 스레드는 `find` 로만 읽는다).
        const bool bPendingWaiting = _pending._key != 0 && _pending._bSubmitted == SW_FALSE;
        if ( bPendingWaiting && isEveryInputReady( _pending ) )
        {
            _pending._submitSerial = pCache->getLayerBakeSerial();
            _pending._bakedHandle  = findResultHandle( _pending ); // 맡길 때의 타깃 — 그 사이 장치가 바뀌면 아래에서 머티리얼을 바꾼 뒤 2) 가 다시 굽는다
            pCache->requestLayerBake( _pending._request );
            _pending._bSubmitted = SW_TRUE;
        }
    }

    void SkinLayerBakeBinding::release( MaterialInstance* pInstance )
    {
        if ( pInstance != nullptr && _applied._key != 0 )
        {
            pInstance->setTextureParameter( MaterialStandardPropertyInfo::makeName( MaterialStandardProperty::AlbedoMap ), string_view{} ); // 빈 경로 = 덮어쓰기를 지운다(부모의 알베도로 돌아간다)
            pInstance->setTextureParameter( hashed_string( kSurfaceParameter ), string_view{} );
        }
        _applied             = BakeSet{};
        _pending             = BakeSet{};
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( game::findSubsystem<AssetManager>() ); // 에셋 서비스가 먼저 내려갔으면(종료) 놓을 것이 없다
        for ( SmearTexture& texture : _listSmearTexture )
        {
            texture._load = TextureHandle{};
            if ( pCache != nullptr && texture._path.empty() == false )
                pCache->releaseCPUTexture( texture._path );
        }
        _listSmearTexture.clear();
    }
} // namespace sw
