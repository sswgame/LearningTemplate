#include "pch.h"

#include "Editor/Panels/Catalog/Model/CatalogDomainEditModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Panels/Catalog/Model/CatalogValidation.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 편집 명령이 가리킨 원소가 문서에 없을 때의 오류입니다(낡은 번호 — 되돌린 뒤의 행). */
        Error makeNoElementError()
        {
            return Error{ ErrorKind::InvalidArgument, "the document has no such element" };
        }

        /** @brief 저장 꼴이 GUID 참조인 칸 형식이면 true 입니다. */
        bool isAssetReferenceType( const hashed_string& typeName )
        {
            static const hashed_string s_assetRefName{ AssetRefBase::kTypeName };
            static const hashed_string s_dataPathName{ DataPath::kTypeName };
            return typeName == s_assetRefName || typeName == s_dataPathName;
        }
    } // namespace

    CatalogDomainEditModel::CatalogDomainEditModel( CommandStack& stack, const AssetTypeDesc& kind, CatalogDocument::InteractionDelegate readInteraction, CatalogFieldNaming naming )
        : _session{ stack, nullptr, std::move( readInteraction ) }
        , _kind{ kind }
        , _loaderWarningCount{ 0 }
        , _fieldNaming{ naming }
        , _bRuntimeLoaded{ SW_FALSE }
        , _bRowMismatch{ SW_FALSE }
    {
        // Ctrl+Z · History 창 · 단추 어느 입구로 되돌려도 런타임 사본과 행이 원문을 따라간다
        _session.editDocument().setUndoAppliedDelegate( SW_DELEGATE_METHOD( Delegate<void()>, &CatalogDomainEditModel::rebuild, this ) );
    }

    CatalogDomainEditModel::~CatalogDomainEditModel() = default;

    ToolAssetLoadResult CatalogDomainEditModel::loadDocument( string_view path )
    {
        const ToolAssetLoadResult result = _session.loadDocument( path );
        if ( result == ToolAssetLoadResult::Malformed )
            return result;
        // 세션은 종류를 경로로 가린다(경로 규칙 · 팩 선언). 이 모델의 종류는 정해져 있어 그것으로 적는다 — 경로로 가릴 수 없는 사본도 같은 로더로 검증한다.
        _session.setKindLabel( _kind._name );
        rebuild();
        return result;
    }

    bool CatalogDomainEditModel::load( string_view text )
    {
        _session.open( _kind._name, text );
        rebuild();
        return isRuntimeLoaded();
    }

    void CatalogDomainEditModel::rebuild()
    {
        const CatalogDocument& document = _session.getDocument();
        vector<string>         listWarning;
        const bool             bLoaded = document.isParsed() && readWithLoader( document.getText(), listWarning );
        _bRuntimeLoaded                = bLoaded ? SW_TRUE : SW_FALSE;
        _loaderWarningCount            = static_cast<uint32>( listWarning.size() );
        refreshRows();
    }

    void CatalogDomainEditModel::refreshRows()
    {
        _bRowMismatch = SW_FALSE;
        rebuildRows();
    }

    bool CatalogDomainEditModel::matchRuntimeCount( size_t elementCount, size_t runtimeCount )
    {
        if ( elementCount == runtimeCount )
            return true;
        _bRowMismatch = SW_TRUE;
        return false;
    }

    void CatalogDomainEditModel::reportEdit( bool bEdited )
    {
        if ( bEdited )
        {
            // 고친 글은 아직 검증하지 않았다 — 앞 저장의 결과를 그대로 두면 지금 글의 판정처럼 읽힌다
            _session.clearValidation();
            _session.clearStatus();
        }
        else if ( _session.getDocument().isParsed() && _session.getDocument().getError().empty() == false )
        {
            // 깨진 원문의 이유는 문서 상태라 옮기지 않는다(창이 그 자리에서 보인다)
            _session.setStatus( _session.getDocument().getError() );
            _session.editDocument().setError( string_view{} );
        }
    }

    bool CatalogDomainEditModel::isNewEntry( float32 entered, float32 current, int32 decimalCount )
    {
        constexpr float64 kDecimalBase = 10.0;
        float64           scale        = 1.0;
        for ( int32 decimal = 0; decimal < decimalCount; ++decimal )
        {
            scale *= kDecimalBase;
        }
        // printf 처럼 가운데 값은 짝수로 맞춘다(0.0625 는 `%.3f` 로 0.062 다). `MathUtil::round` 는 0.063 을 낸다
        const float32 shown = static_cast<float32>( std::nearbyint( static_cast<float64>( current ) * scale ) / scale );
        return entered != current && entered != shown;
    }

    bool CatalogDomainEditModel::readWithLoader( string_view text, vector<string>& outListWarning )
    {
        return CatalogValidation::validateWithLoader( SW_DELEGATE_LAMBDA( Delegate<bool()>, [this, text]()
        { return loadRuntime( text ); } ),
                                                      outListWarning );
    }

    bool CatalogDomainEditModel::commitEdit( const expected<string>& edited )
    {
        CatalogDocument& document = _session.editDocument();
        if ( edited.has_value() == false )
        {
            document.setError( edited.error() );
            return false;
        }
        if ( hasRowMismatch() )
        {
            document.setError( SW_LOCKEY( "EdStatus", "CatalogConditionMismatch" ) );
            return false;
        }
        // 런타임 로더가 읽지 못하는 글과 새 경고를 낳는 글은 넣지 않는다 — 경고는 로더가 그 항목을 뺐다는 뜻이라 게임에서 조용히 사라진다.
        // 연 파일이 이미 내던 경고 수까지는 받는다(그 파일의 다른 곳은 고칠 수 있어야 한다). 이유는 로더가 남긴 마지막 줄이다(없으면 고정 문장).
        const string&  candidate = *edited;
        vector<string> listWarning;
        const bool     bLoaded  = readWithLoader( candidate, listWarning );
        const bool     bRefused = bLoaded == false || listWarning.size() > _loaderWarningCount;
        if ( bRefused )
        {
            if ( listWarning.empty() )
                document.setError( "the game loader refuses the edited data" );
            else
                document.setError( listWarning.back() );
            if ( bLoaded )
                rebuild(); // 런타임 사본이 후보 글의 것이 됐다 — 문서 글의 것으로 되돌린다
            return false;
        }
        if ( document.replaceTextChecked( candidate ) == false )
        {
            rebuild(); // 런타임 사본은 후보 글의 것이다 — 문서 글의 것으로 되돌린다
            return false;
        }
        _bRuntimeLoaded     = SW_TRUE;
        _loaderWarningCount = static_cast<uint32>( listWarning.size() );
        refreshRows();
        return true;
    }

    bool CatalogDomainEditModel::setAttributes( int32 element, const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        vector<CatalogElementAttribute> listEdit;
        listEdit.reserve( listAttribute.size() );
        for ( const CatalogXMLNewAttribute& attribute : listAttribute )
        {
            listEdit.push_back( CatalogElementAttribute{ element, attribute._name, attribute._value } );
        }
        return editElements( listEdit, {} );
    }

    expected<string> CatalogDomainEditModel::applyAttributes( string text, const vector<CatalogElementAttribute>& listAttribute )
    {
        // 한 곳을 고치면 뒤 글의 자리가 밀린다 — 고칠 때마다 다시 훑어 원소를 번호로 다시 짚는다. 속성은 원소 번호를 바꾸지 않는다.
        CatalogXMLText draft;
        for ( const CatalogElementAttribute& attribute : listAttribute )
        {
            const expected<void> parsed = draft.parse( text );
            if ( parsed.has_value() == false )
                return unexpected( parsed.error() );
            if ( draft.hasElement( attribute._element ) == false )
                return unexpected( makeNoElementError() );
            const CatalogXMLElement& element = draft.getElement( attribute._element );
            expected<string>         edited  = attribute._value.has_value() ? CatalogXMLText::setAttributeValue( text, element, attribute._name, *attribute._value )
                                                                            : CatalogXMLText::removeAttribute( text, element, attribute._name );
            if ( edited.has_value() == false )
                return edited;
            text = std::move( *edited );
        }
        return text;
    }

    bool CatalogDomainEditModel::editElements( const vector<CatalogElementAttribute>& listAttribute, vector<int32> listRemovedElement )
    {
        const expected<string> attributesSet = applyAttributes( _session.getDocument().getText(), listAttribute );
        if ( attributesSet.has_value() == false )
            return commitEdit( attributesSet );
        // 원소는 문서의 뒤에서 앞으로 빼서 남은 번호를 지킨다
        string         text = *attributesSet;
        CatalogXMLText draft;
        VectorUtil::sort( listRemovedElement, []( int32 left, int32 right )
        { return left > right; } );
        for ( const int32 removed : listRemovedElement )
        {
            const expected<void> parsed = draft.parse( text );
            if ( parsed.has_value() == false )
                return commitEdit( unexpected( parsed.error() ) );
            if ( draft.hasElement( removed ) == false )
                return commitEdit( unexpected( makeNoElementError() ) );
            expected<string> edited = CatalogXMLText::removeElement( text, draft.getElement( removed ) );
            if ( edited.has_value() == false )
                return commitEdit( edited );
            text = std::move( *edited );
        }
        return commitEdit( expected<string>{ std::move( text ) } );
    }

    bool CatalogDomainEditModel::removeAttribute( int32 element, string_view name )
    {
        const CatalogXMLElement* pElement = findElement( element );
        if ( pElement == nullptr )
            return commitEdit( unexpected( makeNoElementError() ) );
        return commitEdit( CatalogXMLText::removeAttribute( _session.getDocument().getText(), *pElement, name ) );
    }

    bool CatalogDomainEditModel::setText( int32 element, string_view name, string_view value )
    {
        const CatalogXMLElement* pElement = findElement( element );
        if ( pElement == nullptr )
            return commitEdit( unexpected( makeNoElementError() ) );
        if ( pElement->getAttributeValue( name ) == value )
            return false;
        if ( value.empty() )
            return removeAttribute( element, name );
        return setAttributes( element, {
                                           CatalogXMLNewAttribute{ string( name ), string( value ) }
        } );
    }

    bool CatalogDomainEditModel::addElement( int32 parent, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        const CatalogXMLElement* pParent = findElement( parent );
        if ( pParent == nullptr )
            return commitEdit( unexpected( makeNoElementError() ) );
        const CatalogDocument& document = _session.getDocument();
        return commitEdit( CatalogXMLText::appendChildElement( document.getText(), *pParent, document.getParsed().getElements(), name, listAttribute ) );
    }

    bool CatalogDomainEditModel::duplicateElement( int32 element, const vector<CatalogXMLNewAttribute>& listAttribute )
    {
        const CatalogXMLElement* pElement = findElement( element );
        if ( pElement == nullptr )
            return commitEdit( unexpected( makeNoElementError() ) );
        const expected<string> copied = CatalogXMLText::duplicateElement( _session.getDocument().getText(), *pElement );
        if ( copied.has_value() == false )
            return commitEdit( copied );
        CatalogXMLText       draft;
        const expected<void> parsed = draft.parse( *copied );
        if ( parsed.has_value() == false )
            return commitEdit( unexpected( parsed.error() ) );
        // 복사본은 원본의 다음 형제다 — 앞 원소의 번호는 그대로이고, 원본에 자식이 있으면 그 수만큼 뒤 번호다
        int32 copy = element;
        for ( const int32 sibling : draft.getElement( *draft.getElement( element )._parent )._listChild )
        {
            copy = sibling;
            if ( sibling > element )
                break;
        }
        vector<CatalogElementAttribute> listEdit;
        listEdit.reserve( listAttribute.size() );
        for ( const CatalogXMLNewAttribute& attribute : listAttribute )
        {
            listEdit.push_back( CatalogElementAttribute{ copy, attribute._name, attribute._value } );
        }
        return commitEdit( applyAttributes( *copied, listEdit ) );
    }

    bool CatalogDomainEditModel::removeElement( int32 element )
    {
        const CatalogXMLElement* pElement = findElement( element );
        if ( pElement == nullptr )
            return commitEdit( unexpected( makeNoElementError() ) );
        return commitEdit( CatalogXMLText::removeElement( _session.getDocument().getText(), *pElement ) );
    }

    void CatalogDomainEditModel::collectFieldRows( int32 element, const TypeInfo& type, const void* pValue, vector<CatalogFieldRow>& outListRow ) const
    {
        outListRow.clear();
        const CatalogXMLElement* pElement = findElement( element );
        if ( pElement == nullptr )
            return;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            if ( prop._bIsContainer == SW_TRUE )
                continue;
            const ReflectValueTypeInfo valueType = prop.resolveValueTypes( context.getTypeRegistry() );
            CatalogFieldRow            row{};
            row._name    = _fieldNaming == CatalogFieldNaming::Attribute ? XMLFields::getAttributeName( prop ) : string( prop._name.view() );
            row._tooltip = prop._metadata->getEditor()._tooltip;

            // 적힌 글을 그대로 보인다(쓴 자릿수 · 단위가 남는다). 구조체 값의 기본값은 한 줄 글이 아니라 비워 둔다.
            const string* pWritten = pElement->findAttributeValue( row._name );
            if ( pWritten != nullptr )
                row._text = *pWritten;
            else if ( valueType.findStructType() == nullptr )
                row._text = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pValue }, context );

            if ( isAssetReferenceType( prop._typeName ) )
            {
                row._kind                                      = CatalogFieldKind::Asset;
                const expected<AssetReferenceTarget> reference = AssetIndex::readReferenceText( row._text );
                if ( reference.has_value() )
                    row._text = reference->_path;
            }
            else if ( valueType._pEnum != nullptr )
            {
                row._kind  = CatalogFieldKind::Enum;
                row._pEnum = valueType._pEnum;
                row._value = valueType._pEnum->readValueFromMemory( prop.getRawPointer( pValue ) );
            }
            else if ( valueType._builtinIndex == ReflectBuiltinIndex::kbool )
            {
                row._kind  = CatalogFieldKind::Flag;
                row._value = prop.getValue<bool>( pValue ) ? 1 : 0;
            }
            outListRow.push_back( std::move( row ) );
        }
    }

    bool CatalogDomainEditModel::commitField( int32 element, const CatalogFieldRow& row, string_view entered )
    {
        if ( row._kind == CatalogFieldKind::Asset && entered.empty() == false )
            return setField( element, row._name, AssetIndex::makeIndexedReferenceText( entered ) );
        return setField( element, row._name, entered );
    }

    void CatalogDomainEditModel::collectChildren( int32 parent, string_view name, vector<int32>& outListElement ) const
    {
        outListElement.clear();
        const CatalogXMLElement* pParent = findElement( parent );
        if ( pParent == nullptr )
            return;
        const CatalogXMLText& parsed = _session.getDocument().getParsed();
        for ( const int32 child : pParent->_listChild )
        {
            // 로더는 원소 이름의 대소문자를 가리지 않는다(`XMLNode::isSameName`) — 같은 판정이어야 런타임 값과 수가 맞는다
            if ( StringUtil::equals( parsed.getElement( child )._name, name, TextCase::IgnoreCase ) )
                outListElement.push_back( child );
        }
    }

    void CatalogDomainEditModel::collectItems( int32 parent, string_view containerName, vector<int32>& outListElement ) const
    {
        outListElement.clear();
        const CatalogXMLElement* pParent = findElement( parent );
        if ( pParent == nullptr )
            return;
        const CatalogXMLText&    parsed     = _session.getDocument().getParsed();
        const CatalogXMLElement* pContainer = parsed.findChild( *pParent, containerName );
        if ( pContainer == nullptr )
            return;
        for ( const int32 child : pContainer->_listChild )
        {
            if ( parsed.getElement( child )._name != DataInheritance::kWhenElement )
                outListElement.push_back( child );
        }
    }

    optional<float32> CatalogDomainEditModel::findNumber( const CatalogXMLElement& element, string_view name )
    {
        const string* pValue = element.findAttributeValue( name );
        float32       value  = 0.0f;
        if ( pValue == nullptr || StringUtil::parseFloat( *pValue, value ) == false )
            return nullopt;
        return value;
    }

    CatalogXMLNewAttribute CatalogDomainEditModel::makeNumber( string_view name, float32 value )
    {
        utf8         arrDigit[constant::buffer::kMax32]{};
        const uint32 length = StringUtil::formatNumber( arrDigit, constant::buffer::kMax32, value );
        return CatalogXMLNewAttribute{ string( name ), string( string_view{ arrDigit, length } ) };
    }

    CatalogXMLNewAttribute CatalogDomainEditModel::makeInteger( string_view name, int64 value )
    {
        utf8         arrDigit[constant::buffer::kMax32]{};
        const uint32 length = StringUtil::formatNumber( arrDigit, constant::buffer::kMax32, value );
        return CatalogXMLNewAttribute{ string( name ), string( string_view{ arrDigit, length } ) };
    }

    string CatalogDomainEditModel::makeUniqueText( const vector<int32>& listElement, string_view name, string_view base ) const
    {
        vector<string_view> listUsed;
        listUsed.reserve( listElement.size() );
        for ( const int32 element : listElement )
        {
            const CatalogXMLElement* pElement = findElement( element );
            if ( pElement != nullptr )
                listUsed.push_back( pElement->getAttributeValue( name ) );
        }
        return makeUniqueName( listUsed, base );
    }

    string CatalogDomainEditModel::makeUniqueName( const vector<string_view>& listUsed, string_view base )
    {
        string candidate( base );
        for ( uint32 number = 2; VectorUtil::contains( listUsed, string_view( candidate ) ); ++number )
        {
            StringBuilder<constant::buffer::kMax128> numbered; // 파일에 저장되는 id 라 자르지 않는다
            numbered.appendFormat( "%#_%#", base, number );
            candidate = numbered.toString();
        }
        return candidate;
    }

    const CatalogXMLElement* CatalogDomainEditModel::findElement( int32 element ) const
    {
        const CatalogXMLText& parsed = _session.getDocument().getParsed();
        return parsed.hasElement( element ) ? &parsed.getElement( element ) : nullptr;
    }
} // namespace sw::editor
