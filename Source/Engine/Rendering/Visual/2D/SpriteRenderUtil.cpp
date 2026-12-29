#include "pch.h"

#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"

#include "Core/Hash/RandomMix.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/AssetCache.h"
#include "Engine/Data/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    namespace
    {
        struct SpriteRenderUtilInternal
        {
            /** @brief 텍스처 인스턴스 표의 키입니다 — 부모 머티리얼과 텍스처. */
            struct TextureInstanceKey
            {
                Material*     _pParent{ nullptr };
                hashed_string _texture{};
                hashed_string _normalMap{};

                bool operator==( const TextureInstanceKey& other ) const
                {
                    return _pParent == other._pParent && _texture == other._texture && _normalMap == other._normalMap;
                }
                /** @brief 표의 키 해시입니다(`DefaultHash` 가 부른다). */
                size_t computeHash() const noexcept
                {
                    return std::hash<const void*>{}( _pParent ) ^ ( static_cast<size_t>( _texture.getHash() ) * RandomMix::kGoldenRatio64 ) ^
                           ( static_cast<size_t>( _normalMap.getHash() ) * RandomMix::kFieldMultiplier64 );
                }
            };

            /** @brief (머티리얼, 텍스처) 인스턴스 표의 정책입니다. 표는 에셋 매니저가 내장 캐시로 만들어 소유한다. */
            struct TextureInstanceCachePolicy
            {
                using KeyType                                    = TextureInstanceKey;
                using ValueType                                  = MaterialInstance;
                static constexpr const utf8*      kAssetTypeName = "SpriteTextureInstance";
                static constexpr AssetCacheSource kSource        = AssetCacheSource::Built;
                static constexpr MemoryTag        kMemoryTag     = MemoryTag::Material;
            };

            /** @brief 부모 머티리얼에 텍스처(와 노멀 맵)만 덮어쓴 인스턴스를 만듭니다. */
            static shared_ptr<MaterialInstance> createTextureInstance( const TextureInstanceKey& key )
            {
                shared_ptr<MaterialInstance> instance = MaterialInstance::create( key._pParent );
                instance->setTextureParameter( kMaterialStandardProperties._albedoMap.makeName(), key._texture.c_str() );
                if ( key._normalMap.empty() == false )
                    instance->setTextureParameter( kMaterialStandardProperties._normalMap.makeName(), key._normalMap.c_str() );
                return instance;
            }

            /** @brief (머티리얼, 텍스처) 인스턴스 표입니다. 엔진 서비스가 없으면(캐시를 쓸 엔진이 없다) 멈춘다. */
            static AssetCache<TextureInstanceCachePolicy>& getTextureInstanceCache() { return engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<AssetCache<TextureInstanceCachePolicy>>(); }
        };
    } // namespace

    hashed_string SpriteRenderUtil::getSpriteMaterialPath()
    {
        static const hashed_string s_spriteMaterial( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._spriteMaterial.c_str() ); // 경로의 원본은 *.defaultassets.xml
        return s_spriteMaterial;
    }

    shared_ptr<MaterialInstance> SpriteRenderUtil::getOrCreateTextureInstance( Material* pParent, const hashed_string& texture, const hashed_string& normalMap )
    {
        const SpriteRenderUtilInternal::TextureInstanceKey key{ pParent, texture, normalMap };
        return SpriteRenderUtilInternal::getTextureInstanceCache().getOrCreate( key, &SpriteRenderUtilInternal::createTextureInstance );
    }

    uint32 SpriteRenderUtil::resolveSortKey( const hashed_string& layerName, int32 orderInLayer, string_view ownerLabel )
    {
        const Render2DSettings& settings = engine::EngineScopeUtil::getSubsystem<Render2DSettings>();
        uint32                  sortKey  = 0;
        if ( settings.tryResolveSortKey( layerName, orderInLayer, sortKey ) == false )
            SW_LOG_ERROR_ID( "SpriteRenderUtil.UnknownSortingLayerDrawn", "'%#': unknown sorting layer '%#' - drawn in 'Default' (layers are listed in *.render2d.xml)", ownerLabel, layerName.c_str() );
        return sortKey;
    }

    SW_BUILT_IN_ASSET_CACHE( SpriteTextureInstanceCache, AssetCache<SpriteRenderUtilInternal::TextureInstanceCachePolicy> );
} // namespace sw
