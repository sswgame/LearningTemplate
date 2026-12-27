#include "pch.h"

#include "Dev/Engine/Client/UI/Layout/UIResolutionPresetTable.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    /** @brief 해상도 견본 표의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다). */
    SW_ASSET_TYPE( UIResolutionPresets, AssetTypeDesc::makeDataFile( "uiresolutions", AssetPathRule{ "engine/", {}, "/settings/ui_resolutions.xml" }, AssetTypeLoader::of<UIResolutionPresetTable>() ) );

    uint32 UIResolutionPresetTable::findDefaultIndex() const
    {
        const optional<uint32> index = VectorUtil::findIndexBy<&UIResolutionPreset::_name, uint32>( _resolutions, _defaultResolution );
        SW_ASSERT( index.has_value() ); // validate 가 막는 자리다
        return index.value_or( static_cast<uint32>( _resolutions.size() ) );
    }

    void UIResolutionPresetTable::validate( ValidationContext& context ) const
    {
        if ( _resolutions.empty() )
        {
            context.addError( "UIResolutionPresetTable.NoResolutionsListResolution", "no resolutions in <_resolutions>" );
            return;
        }
        if ( VectorUtil::containsBy<&UIResolutionPreset::_name>( _resolutions, _defaultResolution ) == false )
            context.addError( "UIResolutionPresetTable.DefaultResolutionNotListed", "_defaultResolution '%#' names no row in <_resolutions>", _defaultResolution );
    }
} // namespace sw
