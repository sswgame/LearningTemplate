#include "pch.h"

#include "Engine/Visual/MeshLODSettings.h"

#include "Core/Log/Logger.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    bool MeshLODSettings::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        return ReflectedXMLFile::loadAssetFromDetachedText( xml, sourceLabel, *this );
    }

    bool MeshLODSettings::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    void MeshLODSettings::validate( ValidationContext& context ) const
    {
        // 모든 값이 필수다(0 은 읽지 못한 값).
        if ( _refineHysteresis > 0.0f && _skinnedBoundsScale >= 1.0f && _maxErrorPixels > 0.0f && _referenceViewHeight >= 1.0f )
            return;
        context.addError( "MeshLODSettings.Invalid", "Mesh LOD settings need _refineHysteresis > 0, _skinnedBoundsScale >= 1, _maxErrorPixels > 0 and _referenceViewHeight >= 1" );
    }

    const MeshLODSettings& MeshLODSettings::getDefault()
    {
        static const MeshLODSettings s_settings = []()
        {
            MeshLODSettings settings;
            const bool      bLoaded = settings.loadFromAsset( AssetID{ engine::getSubsystem<EngineDefaultAssets>()._meshLODSettings.get() } );
            SW_LOG_ASSERT( bLoaded, "Mesh LOD settings '%#' could not be loaded", engine::getSubsystem<EngineDefaultAssets>()._meshLODSettings.get() );
            return settings;
        }();
        return s_settings;
    }

    /** @brief 메시 LOD 정책 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( MeshLOD, AssetTypeDef::makeDataFile( "meshlod", AssetPathRule{ {}, {}, "/render/meshlod.xml" }, AssetTypeLoader::of<MeshLODSettings>() ) );
} // namespace sw
