#include "pch.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/StringUtil.h"

#include "Programs/ReflectionParser/Parse/ReflectAnnotationDesc.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    vector<AnnotationFieldType::Range::Term> AnnotationFieldType::Range::splitTerms( const string_view text )
    {
        vector<Term> listTerm;
        for ( const string_view part : StringUtil::split( text, ",", StringUtil::kSplitTrimDropEmpty ) )
        {
            Term& term = listTerm.emplace_back();
            term._text = part;
            if ( StringUtil::parseDouble( part, term._number ) )
            {
                term._type = Term::Type::Number;
                continue;
            }
            const bool bNegate = part.front() == '-';
            term._bNegate      = bNegate ? SW_TRUE : SW_FALSE;
            term._name         = bNegate ? part.substr( 1 ) : part;
            // 필드 이름은 `_` 로 시작한다(필드 이름 규칙). 그 밖의 이름은 상수다.
            if ( term._name.empty() == false && term._name.front() == '_' )
                term._type = StringUtil::isIdentifier( term._name ) ? Term::Type::Field : Term::Type::Invalid;
            else if ( TypeSpelling::isScopedIdentifier( term._name ) )
                term._type = Term::Type::Constant;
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

    ParsedPropertyInfo::ContainerNode::ContainerNode() noexcept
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

    bool ParsedPropertyInfo::ContainerNode::isFlatOrderedSequence() const
    {
        return _bIsContainer == SW_TRUE && _containerCategory == ContainerCategory::Sequence && _keyTypeName.empty() && _elementNested == nullptr && _bInPlaceElementWrite == SW_TRUE;
    }

    ParsedEnumeratorInfo::ParsedEnumeratorInfo() noexcept
        : _name{}
        , _value{ 0 }
        , _line{ 0 }
    {
    }

    AnnotationFieldType::Range::Term::Term() noexcept
        : _text{}
        , _name{}
        , _number{ 0.0 }
        , _type{ Type::Invalid }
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

    ParsedPropertyInfo::LayoutType::LayoutType() noexcept
        : _typeName{}
        , _reason{}
        , _fullyQualifiedName{}
        , _element{ nullptr }
        , _enum{ nullptr }
        , _listMathMember{}
        , _type{ ValueType::Ineligible }
        , _bPacked{ SW_FALSE }
        , _bIntegerMath{ SW_FALSE }
        , _bAngle{ SW_FALSE }
        , _bDuration{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const ParsedPropertyInfo::LayoutType& ParsedPropertyInfo::LayoutType::getLeaf() const noexcept
    {
        const LayoutType* pType = this;
        while ( pType->_element != nullptr )
        {
            pType = pType->_element.get();
        }
        return *pType;
    }

    ParsedPropertyInfo::LayoutType::ValueType ParsedPropertyInfo::LayoutType::getComponentType() const noexcept
    {
        if ( _type != ValueType::Math )
            return _type;
        return _bIntegerMath == SW_TRUE ? ValueType::Integer : ValueType::Float32;
    }

    ParsedPropertyInfo::ParsedPropertyInfo() noexcept
        : _name{}
        , _memberName{}
        , _ownerPath{}
        , _typeName{}
        , _handleTargetTypeName{}
        , _container{}
        , _layoutType{ nullptr }
        , _line{ 0 }
        , _bIsBitField{ SW_FALSE }
        , _bExtraAttributes{ SW_FALSE }
        , _bIsAccessor{ SW_FALSE }
        , _bRepNotifyTakesOldValue{ SW_FALSE }
        , _bPublic{ SW_FALSE }
        , _bHasNameLiteralDefault{ SW_FALSE }
        , _bDevValueType{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ParsedPropertyInfo::applyDerivedValues()
    {
        if ( _exactName.empty() == false )
            _name = _exactName;
        if ( _repNotify.empty() == false )
            _bReplicated = true;
    }

    ParsedFunctionInfo::ParsedFunctionInfo() noexcept
        : _name{}
        , _returnTypeName{}
        , _optionalValueTypeName{}
        , _listParameter{}
        , _bConstructor{ SW_FALSE }
        , _bStatic{ SW_FALSE }
        , _bConst{ SW_FALSE }
        , _bSynthesized{ SW_FALSE }
        , _bReturnsExpected{ SW_FALSE }
        , _bReturnsExpectedVoid{ SW_FALSE }
        , _bReturnsVoid{ SW_FALSE }
        , _reserved{ 0 }
    {
        _category = annotation::kDefaultMethodCategory; // 표에서 나온 기반의 칸이라 목록에서 줄 수 없다
    }

    ParsedTypeInfo::ParsedTypeInfo() noexcept
        : _name{}
        , _fullyQualifiedName{}
        , _parentFullyQualifiedName{}
        , _listProperty{}
        , _listDevProperty{}
        , _listMethod{}
        , _listDevMethod{}
        , _listEvent{}
        , _listInterfaceExport{}
        , _site{}
        , _baseCount{ 0 }
        , _bReflectBody{ SW_FALSE }
        , _bComponentFactory{ SW_FALSE }
        , _bParentReflected{ SW_FALSE }
        , _bComponent{ SW_FALSE }
        , _bHidden{ SW_FALSE }
        , _reserved{ 0 }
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
        return _tickMode.empty() == false || _bAbstract == false;
    }

    ParsedEnumInfo::ParsedEnumInfo() noexcept
        : _name{}
        , _fullyQualifiedName{}
        , _listEnumerator{}
        , _underlyingType{}
        , _site{}
        , _bNamespaceScope{ SW_FALSE }
        , _bHidden{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    const ParsedEnumeratorInfo* ParsedEnumInfo::findEnumerator( const string_view enumeratorText ) const
    {
        if ( enumeratorText.empty() )
            return nullptr;
        const string_view leaf = TypeSpelling::getScopeLeaf( enumeratorText );
        for ( const ParsedEnumeratorInfo& en : _listEnumerator )
        {
            if ( en._name == enumeratorText || en._name == leaf )
                return &en;
        }
        return nullptr;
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
