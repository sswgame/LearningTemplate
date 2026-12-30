#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/ReflectionSchema/ReflectUnit.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/Widget/Model/EditorDisplayNameUtil.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectPropertyVisitor.h"
#include "Foundation/Reflection/TypeInfo.h"

// 인스펙터는 에디터 기능이라 배포 구성은 이 파일을 짓지 않는다(Editor 빌드 단위 — `Source/Editor/CMakeLists.txt`).
namespace sw::editor
{
    void PropertyGridLayout::collectPropertyGroups( const TypeInfo& type, const vector<hashed_string>& listDrawnName, const EditorListFilter& filter,
                                                    vector<PropertyGridGroup>& outListGroup )
    {
        outListGroup.clear();
        // 상속분은 기반 → 파생 순으로 온다(파생이 같은 이름을 다시 선언하면 그 위치에서 바뀐다 — `TypeInfo::getProperties`).
        // 차례는 걷기 한 곳(`ReflectPropertyVisitor`)이 정한다. 인스턴스 없이 스키마만 걷는다.
        const ReflectPropertyVisitor propertyVisitor{ ReflectVisitParams{} };
        (void)propertyVisitor.visitProperties( type, static_cast<const void*>( nullptr ), [&]( const ReflectVisitConstField& field )
        {
            const PropertyInfo& prop = field._property;
            if ( prop._metadata->getEditor()._inspector == PropertyEditorMetadata::InspectorMode::Hidden )
                return ReflectVisitFlow::Continue;
            for ( const hashed_string& drawnName : listDrawnName )
            {
                if ( drawnName == prop._name )
                    return ReflectVisitFlow::Continue;
            }
            const string label = getPropertyLabel( prop );
            if ( filter.matchesAny( { string_view{ prop._name.c_str() }, string_view{ label }, string_view{ prop._metadata->getEditor()._category.c_str() } } ) == false )
                return ReflectVisitFlow::Continue;

            const string_view  category = prop._metadata->getEditor()._category.empty() ? string_view{ "General" } : string_view{ prop._metadata->getEditor()._category.c_str() };
            PropertyGridGroup* pGroup   = nullptr;
            for ( PropertyGridGroup& group : outListGroup )
            {
                if ( group._category == category )
                {
                    pGroup = &group;
                    break;
                }
            }
            if ( pGroup == nullptr )
            {
                outListGroup.push_back( PropertyGridGroup{ string{ category }, {} } );
                pGroup = &outListGroup.back();
            }
            pGroup->_listItem.push_back( PropertyGridItem{ &prop, nullptr } );
            return ReflectVisitFlow::Continue;
        } );
    }

    PropertyEditState PropertyGridLayout::getEditState( const PropertyInfo& prop, const ObjectAddress instance )
    {
        const PropertyEditConditionFunction pCondition = prop._metadata->_pEditCondition;
        const bool                          bEnabled   = pCondition == nullptr || instance.get() == nullptr || pCondition( instance.get() );
        if ( bEnabled )
            return PropertyEditState::Enabled;
        return prop._metadata->getEditor()._visibleCondition.empty() ? PropertyEditState::Disabled : PropertyEditState::Hidden;
    }

    string PropertyGridLayout::getPropertyLabel( const PropertyInfo& prop )
    {
        return EditorDisplayNameUtil::chooseLabel( prop._metadata->getEditor()._displayName, prop._name.c_str() );
    }

    string PropertyGridLayout::makeUndoLabel( const utf8* pPropertyLabel )
    {
        const bool bUsable = pPropertyLabel != nullptr && pPropertyLabel[0] != '\0' && pPropertyLabel[0] != '#';
        if ( bUsable == false )
            return string( "Edit Property" );
        StringBuilder<constant::buffer::kMax128> labelBuilder;
        labelBuilder.appendFormat( "Edit %#", pPropertyLabel );
        return labelBuilder.toString();
    }

    PropertyInfo PropertyGridLayout::makeElementProperty( const PropertyInfo& containerProp )
    {
        PropertyInfo elementProp{};
        elementProp._typeName             = containerProp._container._elementTypeName;
        elementProp._name                 = containerProp._name;
        elementProp._metadata             = containerProp._metadata;
        elementProp._handleTargetTypeName = containerProp._handleTargetTypeName;
        return elementProp;
    }

    PropertyGridDisplayUnit PropertyGridLayout::getDisplayUnit( const PropertyInfo& prop )
    {
        PropertyGridDisplayUnit unit{};
        const ReflectUnitType   type = prop._metadata->_unit;
        if ( type == ReflectUnitType::Radian )
        {
            unit._scale     = MathUtil::kRadianToDegree;
            unit._dragSpeed = kAngleDragSpeed;
            unit._suffix    = "deg";
            return unit;
        }
        if ( type == ReflectUnitType::Ratio )
        {
            unit._scale     = constant::ratio::kPercent<float32>;
            unit._dragSpeed = kPercentDragSpeed;
            unit._suffix    = "%";
            return unit;
        }
        // 0..100 으로 저장한 백분율은 그대로 보이고 글자만 `%` 다.
        if ( type == ReflectUnitType::Percent )
        {
            unit._dragSpeed = kPercentDragSpeed;
            unit._suffix    = "%";
            return unit;
        }
        if ( const ReflectUnit* pUnit = ReflectUnit::findUnit( type ) )
        {
            unit._suffix = pUnit->_pName;
            return unit;
        }
        // 표 밖의 자유 글 단위(`Meta = "Units=HP"`)는 글자만 붙인다.
        static const hashed_string s_unitsKey{ "Units" }; // 행마다 intern 표를 찾지 않는다
        const string*              pLabel = prop.findCustomMeta( s_unitsKey );
        if ( pLabel != nullptr )
            unit._suffix = *pLabel;
        return unit;
    }

    string PropertyGridLayout::appendUnitSuffix( const utf8* pNumberFormat, const string& suffix )
    {
        string format = ( pNumberFormat != nullptr ) ? pNumberFormat : "";
        if ( suffix.empty() )
            return format;
        format += " ";
        for ( const utf8 letter : suffix )
        {
            format += letter;
            if ( letter == '%' )
                format += '%';
        }
        return format;
    }

    PropertyGridNumericRange PropertyGridLayout::getNumericRange( const PropertyInfo& prop, const ObjectAddress instance )
    {
        const PropertyMetadata&  meta = *prop._metadata;
        PropertyGridNumericRange range;
        // 허용 범위는 읽기 공통 끝(`PropertyConstraints::isWithinDeclaredRanges`)과 같은 함수로 푼다 — 필드 경계는 그 객체의 지금 값이다.
        const PropertyAllowedRange allowed = prop.computeAllowedRange( instance.get() );
        range._bHasClampMin                = allowed._bHasMin;
        range._bHasClampMax                = allowed._bHasMax;
        range._clampMin                    = allowed._min;
        range._clampMax                    = allowed._max;

        const PropertyEditorMetadata& editor = meta.getEditor();
        range._bHasWidgetMin                 = editor._uiMinRange.has_value() || range._bHasClampMin;
        range._bHasWidgetMax                 = editor._uiMaxRange.has_value() || range._bHasClampMax;
        range._widgetMin                     = editor._uiMinRange.has_value() ? static_cast<float64>( *editor._uiMinRange ) : range._clampMin;
        range._widgetMax                     = editor._uiMaxRange.has_value() ? static_cast<float64>( *editor._uiMaxRange ) : range._clampMax;

        static const hashed_string s_sliderKey{ "Slider" }; // 행마다 intern 표를 찾지 않는다
        const bool                 bSliderMeta = editor._customMeta.find( s_sliderKey ) != nullptr;
        const bool                 bFullClamp  = range._bHasClampMin && range._bHasClampMax;
        const bool                 bFullUI     = editor._uiMinRange.has_value() && editor._uiMaxRange.has_value();
        range._bSlider                         = bFullUI || ( bFullClamp && bSliderMeta );
        return range;
    }

    float64 PropertyGridLayout::clampToAllowedRange( const PropertyGridNumericRange& range, float64 value )
    {
        if ( range._bHasClampMin && value < range._clampMin )
            value = range._clampMin;
        if ( range._bHasClampMax && range._clampMax < value )
            value = range._clampMax;
        return value;
    }

    bool PropertyGridLayout::isColorRequested( const PropertyInfo& prop )
    {
        if ( prop._metadata->getEditor()._bColorHDR )
            return true;
        return StringUtil::contains( prop._name.view(), "color", TextCase::IgnoreCase );
    }

    bool PropertyGridLayout::matchesFileFilter( string_view filter, string_view path )
    {
        filter = StringUtil::trim( filter );
        if ( filter.empty() )
            return true;
        bool bMatched = false;
        StringUtil::forEachToken( filter, ";,", [&]( string_view token )
        {
            const string_view pattern = StringUtil::trim( token );
            // `*.png` 는 확장자 비교, `*` 는 무엇이든, 그 밖은 파일 이름 끝 비교다.
            const string_view suffix = StringUtil::startsWith( pattern, "*" ) ? pattern.substr( 1 ) : pattern;
            bMatched                 = pattern == "*" || pattern == "*.*" || ( suffix.empty() == false && StringUtil::endsWith( path, suffix, TextCase::IgnoreCase ) );
            return bMatched == false;
        } );
        return bMatched;
    }

    string PropertyGridLayout::formatParameterList( const vector<FunctionParameterInfo>& listParameter )
    {
        string text;
        for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
        {
            const FunctionParameterInfo& parameter = listParameter[paramIndex];
            if ( paramIndex > 0 )
                text += ", ";
            text += parameter._typeName;
            if ( parameter._name.empty() == false )
            {
                text += " ";
                text += parameter._name;
            }
            if ( parameter.hasDefaultValue() )
            {
                text += " = ";
                text += parameter._defaultValue;
            }
        }
        return text;
    }
} // namespace sw::editor
