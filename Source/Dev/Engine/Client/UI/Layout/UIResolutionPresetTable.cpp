#include "pch.h"

#include "Dev/Engine/Client/UI/Layout/UIResolutionPresetTable.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistrar.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    /** @brief 해상도 견본 표의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다). */
    SW_ASSET_TYPE( UIResolutionPresets, AssetTypeDef::makeDataFile( "uiresolutions", AssetPathRule{ "engine/", {}, "/settings/uiresolutions.xml" }, AssetTypeLoader::of<UIResolutionPresetTable>() ) );
} // namespace sw

namespace sw
{
    uint32 UIResolutionPresetTable::findDefaultIndex() const
    {
        const optional<uint32> index = VectorUtil::findIndexBy<&UIResolutionPreset::_name, uint32>( _listResolution, _defaultResolution );
        SW_ASSERT( index.has_value() ); // validate 가 막는 자리다
        return index.value_or( static_cast<uint32>( _listResolution.size() ) );
    }

    void UIResolutionPresetTable::validate( ValidationContext& context ) const
    {
        if ( _listResolution.empty() )
        {
            context.addError( "UIResolutionPresetTable.NoResolutionsListResolution", "no resolutions in <_listResolution>" );
            return;
        }
        if ( VectorUtil::containsBy<&UIResolutionPreset::_name>( _listResolution, _defaultResolution ) == false )
            context.addError( "UIResolutionPresetTable.DefaultResolutionNotListed", "_defaultResolution '%#' names no row in <_listResolution>", _defaultResolution );
    }
} // namespace sw
