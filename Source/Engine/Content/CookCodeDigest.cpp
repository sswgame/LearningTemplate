#include "pch.h"

#include "Engine/Content/CookCodeDigest.h"

#include "CookCodeDigest.gen.h"

namespace
{
    /** @brief @p cooker 의 코드 지문을 찾는 입력 목록의 키입니다. 지문을 나눠 쓰는 작업만 이름과 다르다. */
    const utf8* findDigestKey( const sw::CookerID cooker )
    {
        switch ( cooker )
        {
            case sw::CookerID::PackReach:
            case sw::CookerID::PackGameRules:
                return sw::CookCodeDigest::getName( sw::CookerID::Pack );
            case sw::CookerID::Shader:
                return "ShaderCompiler";
            default:
                return sw::CookCodeDigest::getName( cooker );
        }
    }
} // namespace

namespace sw
{
    const utf8* CookCodeDigest::getName( const CookerID cooker )
    {
        switch ( cooker )
        {
            case CookerID::Scene:
                return "Scene";
            case CookerID::SceneSplineRoad:
                return "SceneSplineRoad";
            case CookerID::SceneTerrainLayers:
                return "SceneTerrainLayers";
            case CookerID::SceneWaterSurface:
                return "SceneWaterSurface";
            case CookerID::ScenePreload:
                return "ScenePreload";
            case CookerID::SceneHLODMesh:
                return "SceneHLODMesh";
            case CookerID::Prefab:
                return "Prefab";
            case CookerID::NavMesh:
                return "NavMesh";
            case CookerID::Localization:
                return "Localization";
            case CookerID::VertexAnimation:
                return "VertexAnimation";
            case CookerID::Pack:
                return "Pack";
            case CookerID::PackReach:
                return "PackReach";
            case CookerID::PackGameRules:
                return "PackGameRules";
            case CookerID::Shader:
                return "Shader";
            case CookerID::TextureImport:
                return "TextureImport";
            case CookerID::ModelImport:
                return "ModelImport";
            case CookerID::HeightfieldImport:
                return "HeightfieldImport";
            case CookerID::OutfitAtlasImport:
                return "OutfitAtlasImport";
            case CookerID::LipSyncImport:
                return "LipSyncImport";
            case CookerID::Count:
                break;
        }
        return "";
    }

    uint64 CookCodeDigest::find( const CookerID cooker )
    {
        const string_view key = findDigestKey( cooker );
        for ( const CookCodeDigestRow& row : cookcode::kArrRow )
        {
            if ( key == row._pName )
                return row._digest;
        }
        return 0;
    }

    const utf8* CookCodeDigest::getShaderCompilerVersion()
    {
        return cookcode::kShaderCompilerVersion;
    }
} // namespace sw
