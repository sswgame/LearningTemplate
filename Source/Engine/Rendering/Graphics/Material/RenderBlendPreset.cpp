#include "pch.h"

#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/Pack/AssetCookRoot.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

namespace sw
{
    namespace
    {
        struct RenderBlendPresetInternal
        {
            /** @brief 프리셋 표를 읽습니다(기동이 한 번 부른다). 못 읽으면 오류를 남기고 nullptr 이라 기동이 멈춘다. */
            static shared_ptr<const RenderBlendPresetTable> load()
            {
                shared_ptr<RenderBlendPresetTable> pTable = make_shared<RenderBlendPresetTable>();
                if ( ReflectedXMLFile::loadDesc( AssetID{ string_view( RenderBlendPresetTable::kAssetPath ) }, *pTable ) == false )
                {
                    SW_LOG_ERROR_ID( "RenderBlendPresetTable.LoadFailed", "The blend preset table '%#' could not be loaded", RenderBlendPresetTable::kAssetPath );
                    return nullptr;
                }
                return pTable;
            }
        };

        using LoadedRenderBlendPresets = EngineStartupSettings<RenderBlendPresetTable, &RenderBlendPresetInternal::load>;
    } // namespace

    const RenderBlendPreset* RenderBlendPresetTable::find( string_view name )
    {
        const RenderBlendPresetTable& table = engine::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<LoadedRenderBlendPresets>();
        for ( const RenderBlendPreset& preset : table._listPreset )
        {
            if ( preset._name == name )
                return &preset;
        }
        return nullptr;
    }
} // namespace sw

// 블렌드 프리셋 표는 상수 경로로 읽는다 - 쓰는 것만 담는 팩 쿠킹의 뿌리다(`AssetCookRoot.h`).
SW_ASSET_COOK_ROOT( RenderBlendPresets, ::sw::RenderBlendPresetTable::kAssetPath );
