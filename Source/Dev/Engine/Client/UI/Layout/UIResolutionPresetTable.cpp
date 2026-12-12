#include "pch.h"

#include "Dev/Engine/Client/UI/Layout/UIResolutionPresetTable.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/ReflectedXMLFile.h"

namespace sw
{
    /** @brief 해상도 견본 표의 데이터 파일 종류입니다(스키마 테스트가 이 줄로 표를 읽어 본다). */
    SW_ASSET_TYPE( UIResolutionPresets, AssetTypeDef::makeDataFile( "uiresolutions", AssetPathRule{ "engine/", {}, "/settings/uiresolutions.xml" }, AssetTypeLoader::of<UIResolutionPresetTable>() ) );
} // namespace sw

namespace sw
{
    namespace
    {
        struct UIResolutionPresetTableInternal
        {
            /** @brief 이름이 @p name 인 줄 번호입니다. 없으면 줄 수입니다. */
            static uint32 findPresetIndex( const vector<UIResolutionPreset>& listResolution, const string& name )
            {
                const uint32 count = static_cast<uint32>( listResolution.size() );
                for ( uint32 index = 0; index < count; ++index )
                {
                    if ( listResolution[index]._name == name )
                        return index;
                }
                return count;
            }
        };
    } // namespace

    uint32 UIResolutionPresetTable::findDefaultIndex() const
    {
        const uint32 index = UIResolutionPresetTableInternal::findPresetIndex( _listResolution, _defaultResolution );
        SW_ASSERT( index < _listResolution.size() ); // validate 가 막는 자리다
        return index;
    }

    void UIResolutionPresetTable::validate( ValidationContext& context ) const
    {
        if ( _listResolution.empty() )
        {
            context.addError( "UIResolutionPresetTable.NoResolutionsListResolution", "no resolutions in <_listResolution>" );
            return;
        }
        if ( UIResolutionPresetTableInternal::findPresetIndex( _listResolution, _defaultResolution ) == _listResolution.size() )
            context.addError( "UIResolutionPresetTable.DefaultResolutionNotListed", "_defaultResolution '%#' names no row in <_listResolution>", _defaultResolution );
    }
} // namespace sw
