#include "pch.h"

#include "Engine/UI/Layout/UIResolutionPresetTable.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    /** @brief 해상도 견본 표의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다). */
    SW_ASSET_TYPE( UIResolutionPresets, AssetTypeDef::makeDataFile( "uiresolutions", AssetPathRule{ "engine/", {}, "/settings/uiresolutions.xml" }, AssetTypeLoader::of<UIResolutionPresetTable>() ) );
} // namespace sw

namespace sw
{
    void UIResolutionPresetTable::validate( ValidationContext& context ) const
    {
        if ( _listResolution.empty() )
            context.addError( "UIResolutionPresetTable.NoResolutionsListResolution", "no resolutions in <_listResolution>" );
    }
} // namespace sw
