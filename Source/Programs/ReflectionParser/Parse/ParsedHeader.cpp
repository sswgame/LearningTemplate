#include "pch.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    vector<ParsedRangeTerm> ParsedRangeExpr::splitTerms( const string_view text )
    {
        vector<ParsedRangeTerm> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", StringUtil::kSplitTrimDropEmpty ) )
        {
            ParsedRangeTerm& term = listTerm.emplace_back();
            term._text            = part;
            if ( StringUtil::parseDouble( part, term._number ) )
            {
                term._type = RangeTermType::Number;
                continue;
            }
            const bool bNegate = part.front() == '-';
            term._bNegate      = bNegate ? SW_TRUE : SW_FALSE;
            term._name         = bNegate ? part.substr( 1 ) : part;
            // 필드 이름은 `_` 로 시작한다(필드 이름 규칙). 그 밖의 이름은 상수다.
            if ( term._name.empty() == false && term._name.front() == '_' )
                term._type = StringUtil::isIdentifier( term._name ) ? RangeTermType::Field : RangeTermType::Invalid;
            else if ( TypeSpelling::isScopedIdentifier( term._name ) )
                term._type = RangeTermType::Constant;
        }
        return listTerm;
    }

    ParsedEditCondition ParsedEditCondition::split( const string_view text )
    {
        ParsedEditCondition condition{};
        const string_view   trimmed          = StringUtil::trim( text );
        const size_t        equalsPosition   = trimmed.find( "==" );
        const size_t        operatorPosition = equalsPosition != string_view::npos ? equalsPosition : trimmed.find( "!=" );
        string_view         subject          = trimmed;
        if ( operatorPosition != string_view::npos )
        {
            subject          = StringUtil::trim( trimmed.substr( 0, operatorPosition ) );
            condition._op    = trimmed.substr( operatorPosition, 2 );
            condition._value = StringUtil::trim( trimmed.substr( operatorPosition + 2 ) );
        }
        const bool bNegate = subject.empty() == false && subject.front() == '!';
        condition._bNegate = bNegate ? SW_TRUE : SW_FALSE;
        condition._subject = bNegate ? StringUtil::trim( subject.substr( 1 ) ) : subject;
        return condition;
    }

    ParsedContainerNode::ParsedContainerNode() noexcept
        : _containerType{}
        , _typeName{}
        , _elementTypeName{}
        , _elementIdentity{}
        , _keyTypeName{}
        , _elementNested{ nullptr }
        , _containerCategory{ ContainerCategory::None }
        , _bIsContainer{ SW_FALSE }
        , _bInvalid{ SW_FALSE }
        , _bInPlaceElementWrite{ SW_FALSE }
        , _reserved{ 0 }
        , _padding{ 0 }
    {
    }

    bool ParsedContainerNode::isFlatOrderedSequence() const
    {
        return _bIsContainer == SW_TRUE && _containerCategory == ContainerCategory::Sequence && _keyTypeName.empty() && _elementNested == nullptr && _bInPlaceElementWrite == SW_TRUE;
    }

    ParsedEnumeratorInfo::ParsedEnumeratorInfo() noexcept
        : _name{}
        , _value{ 0 }
        , _displayName{}
        , _tooltip{}
        , _color{}
        , _unit{}
        , _text{}
        , _listCustomMeta{}
        , _bHidden{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ParsedRangeTerm::ParsedRangeTerm() noexcept
        : _text{}
        , _name{}
        , _number{ 0.0 }
        , _type{ RangeTermType::Invalid }
        , _bNegate{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ParsedLayoutEnum::ParsedLayoutEnum() noexcept
        : _fullyQualifiedName{}
        , _underlyingTypeName{}
        , _listEnumerator{}
        , _countEnumerator{}
        , _bIsBitFlag{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    vector<const ParsedEnumeratorInfo*> ParsedLayoutEnum::collectDistinctValues() const
    {
        vector<const ParsedEnumeratorInfo*> listDistinct;
        for ( const ParsedEnumeratorInfo& enumerator : _listEnumerator )
        {
            bool bSkip = enumerator._name == _countEnumerator;
            for ( const ParsedEnumeratorInfo* pSeen : listDistinct )
            {
                bSkip = bSkip || pSeen->_value == enumerator._value;
            }
            if ( bSkip == false )
                listDistinct.push_back( &enumerator );
        }
        return listDistinct;
    }

    ParsedLayoutType::ParsedLayoutType() noexcept
        : _typeName{}
        , _reason{}
        , _fullyQualifiedName{}
        , _element{ nullptr }
        , _enum{ nullptr }
        , _type{ LayoutValueType::Ineligible }
        , _listMathMember{}
        , _bPacked{ SW_FALSE }
        , _bIntegerMath{ SW_FALSE }
        , _bAngle{ SW_FALSE }
        , _bDuration{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const ParsedLayoutType& ParsedLayoutType::getLeaf() const noexcept
    {
        const ParsedLayoutType* pType = this;
        while ( pType->_element != nullptr )
        {
            pType = pType->_element.get();
        }
        return *pType;
    }

    ParsedPropertyInfo::ParsedPropertyInfo() noexcept
        : _name{}
        , _memberName{}
        , _externalKey{}
        , _typeName{}
        , _listAlias{}
        , _category{}
        , _displayName{}
        , _tooltip{}
        , _defaultValue{}
        , _assetType{}
        , _catalogKeyTag{}
        , _repNotify{}
        , _nameSource{}
        , _itemElement{}
        , _editCondition{}
        , _fileFilter{}
        , _watch{}
        , _interfaceName{}
        , _units{}
        , _listCustomMeta{}
        , _handleTargetTypeName{}
        , _container{}
        , _layoutType{ nullptr }
        , _minRangeExpr{}
        , _maxRangeExpr{}
        , _maxCountName{}
        , _minRange{ 0.0f }
        , _maxRange{ 1.0f }
        , _uiMinRange{ 0.0f }
        , _uiMaxRange{ 1.0f }
        , _step{ 0.0f }
        , _maxCount{ 0 }
        , _line{ 0 }
        , _bIsBitField{ SW_FALSE }
        , _bReadOnly{ SW_FALSE }
        , _bXMLAttribute{ SW_FALSE }
        , _bAssetPath{ SW_FALSE }
        , _bWriteTarget{ SW_FALSE }
        , _bHasMinRange{ SW_FALSE }
        , _bHasMaxRange{ SW_FALSE }
        , _bTransient{ SW_FALSE }
        , _bSkipIfEmpty{ SW_FALSE }
        , _bRequired{ SW_FALSE }
        , _bInheritKey{ SW_FALSE }
        , _bRequiredAtRoot{ SW_FALSE }
        , _bInheritParent{ SW_FALSE }
        , _bLooseNumber{ SW_FALSE }
        , _bExtraAttributes{ SW_FALSE }
        , _bChildElement{ SW_FALSE }
        , _bRepeatedElement{ SW_FALSE }
        , _bNonEmpty{ SW_FALSE }
        , _bElementText{ SW_FALSE }
        , _bRawJSON{ SW_FALSE }
        , _bHideInInspector{ SW_FALSE }
        , _bInspectorExtension{ SW_FALSE }
        , _bIsAccessor{ SW_FALSE }
        , _bReplicated{ SW_FALSE }
        , _bSaveGame{ SW_FALSE }
        , _bInterp{ SW_FALSE }
        , _bRepNotifyTakesOldValue{ SW_FALSE }
        , _bHasUIMinRange{ SW_FALSE }
        , _bHasUIMaxRange{ SW_FALSE }
        , _bEditConditionHides{ SW_FALSE }
        , _bColorHDR{ SW_FALSE }
        , _bMultiline{ SW_FALSE }
        , _bHasStep{ SW_FALSE }
        , _bHasMaxCount{ SW_FALSE }
        , _bPublic{ SW_FALSE }
        , _bRuntimeState{ SW_FALSE }
        , _bDefaultName{ SW_FALSE }
        , _bCustomState{ SW_FALSE }
        , _bHasNameLiteralDefault{ SW_FALSE }
        , _padding{ 0 }
    {
    }

    ParsedFunctionInfo::ParsedFunctionInfo() noexcept
        : _name{}
        , _returnTypeName{}
        , _optionalValueTypeName{}
        , _listParameter{}
        , _category{ annotation::kDefaultMethodCategory }
        , _displayName{}
        , _tooltip{}
        , _editorPreview{}
        , _devCommand{}
        , _watch{}
        , _clock{}
        , _maxCallsPerSecondName{}
        , _listCustomMeta{}
        , _maxCallsPerSecond{ 0 }
        , _netRole{ FunctionNetRole::Local }
        , _bReliable{ SW_FALSE }
        , _bValidate{ SW_FALSE }
        , _bCommand{ SW_FALSE }
        , _bConstructor{ SW_FALSE }
        , _bStatic{ SW_FALSE }
        , _bConst{ SW_FALSE }
        , _bCallInEditor{ SW_FALSE }
        , _bSynthesized{ SW_FALSE }
        , _bExec{ SW_FALSE }
        , _bReturnsExpected{ SW_FALSE }
        , _bReturnsExpectedVoid{ SW_FALSE }
        , _bReturnsVoid{ SW_FALSE }
        , _bDevOnly{ SW_FALSE }
        , _reservedReturn{ 0 }
        , _padding{ 0 }
    {
    }

    ParsedTypeInfo::ParsedTypeInfo() noexcept
        : _name{}
        , _fullyQualifiedName{}
        , _parentFullyQualifiedName{}
        , _category{}
        , _displayName{}
        , _tooltip{}
        , _listAlias{}
        , _listRemovedProperty{}
        , _listRemovedType{}
        , _readValidate{}
        , _tickMode{}
        , _versionName{}
        , _listCustomMeta{}
        , _listProperty{}
        , _listDevProperty{}
        , _listMethod{}
        , _listDevMethod{}
        , _listEvent{}
        , _listInterfaceExport{}
        , _site{}
        , _version{ 0 }
        , _baseCount{ 0 }
        , _bAbstract{ SW_FALSE }
        , _bStatic{ SW_FALSE }
        , _bReflectBody{ SW_FALSE }
        , _bComponentFactory{ SW_FALSE }
        , _bHideInMenu{ SW_FALSE }
        , _bNotPlaceable{ SW_FALSE }
        , _bParentReflected{ SW_FALSE }
        , _bComponent{ SW_FALSE }
        , _bHidden{ SW_FALSE }
        , _bInterface{ SW_FALSE }
        , _bDevOnly{ SW_FALSE }
        , _reservedTraits{ 0 }
    {
    }

    const ParsedPropertyInfo* ParsedTypeInfo::findProperty( const string_view memberName ) const
    {
        return VectorUtil::findBy<&ParsedPropertyInfo::_memberName>( _listProperty, memberName );
    }

    bool ParsedTypeInfo::needsTickRegistration() const noexcept
    {
        if ( _bComponent == SW_FALSE )
            return false;
        return _tickMode.empty() == false || _bAbstract == SW_FALSE;
    }

    ParsedEnumInfo::ParsedEnumInfo() noexcept
        : _name{}
        , _fullyQualifiedName{}
        , _listAlias{}
        , _listValueAlias{}
        , _listRemovedEnumerator{}
        , _listCustomMeta{}
        , _listEnumerator{}
        , _invalidEnumerator{}
        , _countEnumerator{}
        , _underlyingType{}
        , _site{}
        , _bIsBitFlag{ SW_FALSE }
        , _bNestedInType{ SW_FALSE }
        , _bHidden{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ParsedHeader::ParsedHeader() noexcept
        : _listType{}
        , _listEnum{}
        , _bHasError{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    string ParsedHeader::makeSourceSite( const string_view path, const uint32 line )
    {
        StringBuilder<constant::buffer::kMax512> site;
        site.appendFormat( "%#:%#", path, line );
        return site.toString();
    }
} // namespace sw
