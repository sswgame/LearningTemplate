#include "pch.h"

#include "Engine/Rendering/Visual/MeshLODSettings.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void MeshLODSettings::validate( ValidationContext& context ) const
    {
        // 모든 값이 필수다(0 은 읽지 못한 값).
        const bool bErrorValuesSet = _refineHysteresis > 0.0f && _maxErrorPixels > 0.0f;
        const bool bScaleValuesSet = _skinnedBoundsScale >= 1.0f && _referenceViewHeight >= 1.0f;
        if ( bErrorValuesSet && bScaleValuesSet )
            return;
        context.addError( "MeshLODSettings.Invalid", "Mesh LOD settings need _refineHysteresis > 0, _skinnedBoundsScale >= 1, _maxErrorPixels > 0 and _referenceViewHeight >= 1" );
    }

    // GPU 컬링(렌더 스레드 패킷)이 처음 읽을 수 있어 기동이 게임 스레드에서 읽어 둔다.
    const MeshLODSettings& MeshLODSettings::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<EngineDefaultSettings<MeshLODSettings, &EngineDefaultAssets::_meshLODSettings>>();
    }

    /** @brief 메시 LOD 정책 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( MeshLOD, AssetTypeDesc::makeDataFile( "meshlod", AssetTypeDesc::PathRule{ {}, {}, "/render/mesh_lod/default.meshlod.xml" }, AssetTypeLoader::of<MeshLODSettings>() ) );
} // namespace sw
