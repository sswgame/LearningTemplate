#include "pch.h"

#include "Editor/Panels/Catalog/Model/CatalogCurve.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Catalog/Model/CatalogDocument.h"

#include "Engine/Curve/FloatCurve.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct CatalogCurveModelInternal
        {
            static constexpr float32 kNewKeyTimeStep   = 0.1f;
            static constexpr float32 kNewKeyFirstValue = 1.0f;

            /** @brief 이름이 @p name 인 첫 자식 원소입니다. 없으면 비어 있습니다. */
            static optional<int32> findChildNamed( const CatalogXMLText& parsed, const CatalogXMLElement& element, string_view name )
            {
                for ( const int32 childIndex : element._listChild )
                {
                    if ( string_view{ parsed.getElement( childIndex )._name } == name )
                        return childIndex;
                }
                return nullopt;
            }

            /** @brief 보간의 파일 이름입니다(`makeFloatCurve` 가 읽는 철자 — 리플렉션 열거자 이름). */
            [[nodiscard]] static string getInterpolationName( CurveInterpolation interpolation )
            {
                return string{ getEnumName( interpolation ) };
            }

            /**
             * @brief @p pType 원소 아래 @p childName 원소의 반사 형식입니다. 모르면 nullptr 입니다.
             * @details 칸이면 그 값 형식(목록 칸은 원소 형식)이고, 칸이 아니면 목록 원소다 — 원소 이름이 @p pType 이거나 그 파생 형식 이름일 때만 그 형식이다(`<_listEmitter><VFXEmitterDef>`).
             */
            [[nodiscard]] static const TypeInfo* findChildType( const TypeInfo* pType, string_view childName )
            {
                if ( pType == nullptr )
                    return nullptr;
                const SerializeContext& context   = SerializeContext::getDefault( SerializePurpose::Authoring );
                const PropertyInfo*     pProperty = pType->findPropertyByNameText( childName );
                if ( pProperty == nullptr )
                {
                    const TypeInfo* pItemType = context.getTypeRegistry().findType( hashed_string( childName ) );
                    return pItemType != nullptr && pItemType->isDerivedFrom( pType ) ? pItemType : nullptr;
                }
                if ( pProperty->_bIsContainer == SW_TRUE )
                    return ValueSerializer::findNestedObjectType( pProperty->_elementTypeName, pProperty->findElementBinding(), context );
                return ValueSerializer::findNestedObjectType( pProperty->_typeName, pProperty->findValueBinding(), context );
            }

            /** @brief 원소 @p elementIndex 의 반사 형식입니다. 루트 원소 이름의 형식에서 칸을 따라 내려간다. 모르면 nullptr 입니다. */
            [[nodiscard]] static const TypeInfo* findElementType( const CatalogXMLText& parsed, int32 elementIndex )
            {
                const CatalogXMLElement& element = parsed.getElement( elementIndex );
                if ( element._parent.has_value() == false )
                    return SerializeContext::getDefault( SerializePurpose::Authoring ).getTypeRegistry().findType( hashed_string( element._name ) );
                return findChildType( findElementType( parsed, *element._parent ), element._name );
            }

            /** @brief @p pType 이 그래디언트(`CatalogGradient::kMeta` 를 단 칸 넷의 형식)이고 @p childName 이 그 칸이면 선언 차례입니다. 아니면 비어 있습니다. */
            [[nodiscard]] static optional<uint32> findGradientChannel( const TypeInfo* pType, string_view childName )
            {
                const bool bGradient = pType != nullptr && pType->findCustomMeta( hashed_string( CatalogGradient::kMeta ) ) != nullptr;
                if ( bGradient == false )
                    return nullopt;
                const PropertyListView listProperty = pType->getPropertiesWithBase();
                const PropertyInfo*    pProperty    = pType->findPropertyByNameText( childName );
                if ( listProperty.size() != CatalogGradient::kChannelCount || pProperty == nullptr )
                    return nullopt;
                for ( uint32 channel = 0; channel < CatalogGradient::kChannelCount; ++channel )
                {
                    if ( &listProperty[channel] == pProperty )
                        return channel;
                }
                return nullopt;
            }

            /** @brief 속성 값을 실수로 읽습니다. 없거나 숫자가 아니면 false 입니다. */
            [[nodiscard]] static bool readFloat( const CatalogXMLElement& element, string_view name, float32& outValue )
            {
                const optional<uint32> attributeIndex = element.findAttribute( name );
                if ( attributeIndex.has_value() == false )
                    return false;
                return StringUtil::parseFloat( element._listAttribute[*attributeIndex]._value, outValue );
            }

            static string makeSegment( const CatalogXMLElement& element )
            {
                string                 segment   = element._name;
                const optional<uint32> nameIndex = element.findAttribute( "_name" );
                if ( nameIndex.has_value() )
                {
                    segment += "(";
                    segment += element._listAttribute[*nameIndex]._value;
                    segment += ")";
                }
                return segment;
            }

            /**
             * @brief 형제 가운데 구간 @p segment 가 겹치면 @p childPosition 앞에 같은 구간이 몇 개인지 돌려줍니다. 겹치지 않으면 비어 있습니다.
             * @details 곡선 창은 고른 곡선을 경로로 다시 찾으므로 `_name` 없는 같은 이름 형제의 경로가 같으면 둘째를 고르고 첫째를 고친다. 언리얼 property path 처럼 차례 `[n]` 을 붙인다.
             *          키 더하기 · 빼기는 `_listKey` 아래만 바꾸고 `_listKey` 는 경로에 들지 않아 이 차례는 밀리지 않는다.
             */
            [[nodiscard]] static optional<uint32> findRepeatOrdinal( const CatalogXMLText& parsed, const CatalogXMLElement& parent, size_t childPosition, string_view segment )
            {
                const string_view childName = parsed.getElement( parent._listChild[childPosition] )._name;
                uint32            ordinal   = 0;
                bool              bRepeated = false;
                for ( size_t position = 0; position < parent._listChild.size(); ++position )
                {
                    const CatalogXMLElement& sibling = parsed.getElement( parent._listChild[position] );
                    const bool               bSame   = position != childPosition && string_view{ sibling._name } == childName && string_view{ makeSegment( sibling ) } == segment;
                    if ( bSame == false )
                        continue;
                    bRepeated = true;
                    if ( position < childPosition )
                        ++ordinal;
                }
                if ( bRepeated == false )
                    return nullopt;
                return ordinal;
            }

            static void readKeys( const CatalogXMLText& parsed, const CatalogXMLElement& listKey, vector<CatalogCurveKey>& outListKey )
            {
                for ( const int32 keyIndex : listKey._listChild )
                {
                    const CatalogXMLElement& keyElement = parsed.getElement( keyIndex );
                    if ( string_view{ keyElement._name } != CatalogCurve::kKeyElementName )
                        continue;
                    CatalogCurveKey key;
                    key._elementIndex                         = keyIndex;
                    const bool             bTime              = readFloat( keyElement, "_time", key._time );
                    const bool             bValue             = readFloat( keyElement, "_value", key._value );
                    const optional<uint32> interpolationIndex = keyElement.findAttribute( "_interpolation" );
                    if ( interpolationIndex.has_value() )
                        key._interpolation = keyElement._listAttribute[*interpolationIndex]._value;
                    // 빈 칸만 키의 기본 보간이다. 모르는 이름(오타)은 기본 보간으로 읽지 않고 틀린 키로 둔다.
                    const bool bInterpolation = key._interpolation.empty() || tryParseEnum<CurveInterpolation>( key._interpolation ).has_value();
                    key._bValid               = bTime && bValue && bInterpolation;
                    outListKey.push_back( std::move( key ) );
                }
            }

            static void visit( const CatalogXMLText& parsed, int32 elementIndex, const TypeInfo* pElementType, const string& prefix, vector<CatalogCurve>& outListCurve )
            {
                const CatalogXMLElement& element = parsed.getElement( elementIndex );
                for ( size_t childPosition = 0; childPosition < element._listChild.size(); ++childPosition )
                {
                    const int32              childIndex = element._listChild[childPosition];
                    const CatalogXMLElement& child      = parsed.getElement( childIndex );
                    if ( string_view{ child._name } == CatalogCurve::kKeyListName )
                        continue;
                    StringBuilder<constant::buffer::kMax256> labelBuilder;
                    if ( prefix.empty() == false )
                        labelBuilder.appendFormat( "%#/", prefix );
                    const string segment = makeSegment( child );
                    labelBuilder.append( segment );
                    const optional<uint32> repeatOrdinal = findRepeatOrdinal( parsed, element, childPosition, segment );
                    if ( repeatOrdinal.has_value() )
                        labelBuilder.appendFormat( "[%#]", *repeatOrdinal );
                    const string          label( labelBuilder.view() );
                    const optional<int32> listKeyIndex = findChildNamed( parsed, child, CatalogCurve::kKeyListName );
                    // 키가 없는 채널(`<_red/>`)은 모양만으로는 곡선인지 알 수 없다 - 그래디언트 형식이 선언한 칸이면 빈 곡선이다.
                    const optional<uint32> gradientChannel = findGradientChannel( pElementType, child._name );
                    if ( listKeyIndex.has_value() || gradientChannel.has_value() )
                    {
                        CatalogCurve curve;
                        curve._label           = label;
                        curve._channel         = child._name;
                        curve._elementIndex    = childIndex;
                        curve._parentIndex     = elementIndex;
                        curve._gradientChannel = gradientChannel;
                        if ( listKeyIndex.has_value() )
                            readKeys( parsed, parsed.getElement( *listKeyIndex ), curve._listKey );
                        outListCurve.push_back( std::move( curve ) );
                        continue;
                    }
                    visit( parsed, childIndex, findChildType( pElementType, child._name ), label, outListCurve );
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void CatalogCurve::collectCurves( const CatalogXMLText& parsed, int32 ownerElement, vector<CatalogCurve>& outListCurve )
    {
        outListCurve.clear();
        const bool bInvalid = parsed.isParsed() == false || ownerElement < 0 || static_cast<size_t>( ownerElement ) >= parsed.getElements().size();
        if ( bInvalid )
            return;
        CatalogCurveModelInternal::visit( parsed, ownerElement, CatalogCurveModelInternal::findElementType( parsed, ownerElement ), string{}, outListCurve );
    }

    const CatalogCurve* CatalogCurve::findByLabel( const vector<CatalogCurve>& listCurve, string_view label )
    {
        for ( const CatalogCurve& curve : listCurve )
        {
            if ( string_view{ curve._label } == label )
                return &curve;
        }
        return nullptr;
    }

    void CatalogCurve::collectGradients( const vector<CatalogCurve>& listCurve, vector<CatalogGradient>& outListGradient )
    {
        outListGradient.clear();
        for ( size_t index = 0; index < listCurve.size(); ++index )
        {
            if ( listCurve[index]._gradientChannel.has_value() == false || *listCurve[index]._gradientChannel != 0 )
                continue;
            optional<int32> arrChannel[CatalogGradient::kChannelCount];
            for ( size_t other = 0; other < listCurve.size(); ++other )
            {
                const CatalogCurve& curve = listCurve[other];
                if ( curve._parentIndex == listCurve[index]._parentIndex && curve._gradientChannel.has_value() )
                    arrChannel[*curve._gradientChannel] = static_cast<int32>( other );
            }
            const bool bAllChannels = arrChannel[1].has_value() && arrChannel[2].has_value() && arrChannel[3].has_value();
            if ( bAllChannels == false )
                continue;
            CatalogGradient gradient;
            gradient._red   = static_cast<int32>( index );
            gradient._green = *arrChannel[1];
            gradient._blue  = *arrChannel[2];
            gradient._alpha = *arrChannel[3];
            // 라벨은 빨강 곡선의 라벨에서 마지막 채널 구간을 뺀 것이다.
            const string& redLabel = listCurve[index]._label;
            const size_t  slash    = redLabel.rfind( '/' );
            gradient._label        = slash == string::npos ? redLabel : redLabel.substr( 0, slash );
            outListGradient.push_back( std::move( gradient ) );
        }
    }

    FloatCurve CatalogCurve::makeFloatCurve( const CatalogCurve& curve )
    {
        FloatCurve result;
        for ( const CatalogCurveKey& key : curve._listKey )
        {
            if ( key._bValid == false )
                continue;
            FloatCurveKey converted;
            converted._time  = key._time;
            converted._value = key._value;
            // 쓰기(`applyEditedCurve`)와 같은 리플렉션 열거자 이름으로 읽는다. 칸이 없으면 키의 기본 보간이다(모르는 이름은 읽을 때 틀린 키로 걸렀다).
            if ( const optional<CurveInterpolation> interpolation = tryParseEnum<CurveInterpolation>( key._interpolation ) )
                converted._interpolation = *interpolation;
            result._listKey.push_back( converted );
        }
        result.sortAndComputeAutoTangents();
        return result;
    }

    float32 CatalogCurve::computeEndTime( const CatalogCurve& curve )
    {
        float32 endTime = 1.0f;
        for ( const CatalogCurveKey& key : curve._listKey )
        {
            if ( key._bValid && key._time > endTime )
                endTime = key._time;
        }
        return endTime;
    }

    bool CatalogCurve::sample( const CatalogCurve& curve, float32 endTime, uint32 sampleCount, vector<float32>& outListValue )
    {
        outListValue.clear();
        if ( sampleCount < 2 )
            return false;
        const FloatCurve floatCurve = makeFloatCurve( curve );
        if ( floatCurve._listKey.empty() )
            return false;
        for ( uint32 index = 0; index < sampleCount; ++index )
        {
            const float32           time  = endTime * static_cast<float32>( index ) / static_cast<float32>( sampleCount - 1 );
            const optional<float32> value = floatCurve.evaluate( time );
            outListValue.push_back( value.value_or( 0.0f ) ); // 키가 있으면 값이 있다(위에서 거른다)
        }
        return true;
    }

    bool CatalogCurve::sampleGradient( const vector<CatalogCurve>& listCurve, const CatalogGradient& gradient, uint32 sampleCount, vector<float4>& outListColor )
    {
        outListColor.clear();
        const CatalogCurve& red     = listCurve[static_cast<size_t>( gradient._red )];
        const CatalogCurve& green   = listCurve[static_cast<size_t>( gradient._green )];
        const CatalogCurve& blue    = listCurve[static_cast<size_t>( gradient._blue )];
        const CatalogCurve& alpha   = listCurve[static_cast<size_t>( gradient._alpha )];
        const float32       endTime = MathUtil::max( MathUtil::max( computeEndTime( red ), computeEndTime( green ) ), MathUtil::max( computeEndTime( blue ), computeEndTime( alpha ) ) );
        vector<float32>     listRed;
        vector<float32>     listGreen;
        vector<float32>     listBlue;
        vector<float32>     listAlpha;
        const bool          bSampled = sample( red, endTime, sampleCount, listRed ) && sample( green, endTime, sampleCount, listGreen ) && sample( blue, endTime, sampleCount, listBlue ) && sample( alpha, endTime, sampleCount, listAlpha );
        if ( bSampled == false )
            return false;
        for ( uint32 index = 0; index < sampleCount; ++index )
        {
            outListColor.push_back( float4{ MathUtil::saturate( listRed[index] ), MathUtil::saturate( listGreen[index] ), MathUtil::saturate( listBlue[index] ), MathUtil::saturate( listAlpha[index] ) } );
        }
        return true;
    }

    bool CatalogCurve::addKey( CatalogDocument& inoutDocument, int32 curveElementIndex )
    {
        using Internal                             = CatalogCurveModelInternal;
        const CatalogXMLText& parsed               = inoutDocument.getParsed();
        const bool            bInvalidElementIndex = parsed.isParsed() == false || curveElementIndex < 0 || static_cast<size_t>( curveElementIndex ) >= parsed.getElements().size();
        if ( bInvalidElementIndex )
        {
            inoutDocument.setError( "the curve element does not exist" );
            return false;
        }
        CommandStack    draftStack{ UndoBufferLimit::makeDraft() };
        CatalogDocument draft{ draftStack };
        (void)draft.load( inoutDocument.getText() ); // 위에서 훑어진 글이다
        optional<int32> listKeyIndex = Internal::findChildNamed( draft.getParsed(), draft.getParsed().getElement( curveElementIndex ), kKeyListName );
        if ( listKeyIndex.has_value() == false )
        {
            if ( draft.addChild( curveElementIndex, kKeyListName, {} ) == false )
            {
                inoutDocument.setError( draft.getError() );
                return false;
            }
            // 고치면 문서가 다시 훑여 인덱스가 바뀐다 - 곡선 원소는 더한 원소보다 앞이라 같은 인덱스로 남는다. 방금 더한 자식이므로 반드시 찾는다.
            listKeyIndex = Internal::findChildNamed( draft.getParsed(), draft.getParsed().getElement( curveElementIndex ), kKeyListName );
        }

        // 새 키의 시각과 값: 마지막 키 뒤 한 걸음에 같은 값, 키가 없으면 시각 0 값 1.
        float32                  time    = 0.0f;
        float32                  value   = Internal::kNewKeyFirstValue;
        const CatalogXMLElement& listKey = draft.getParsed().getElement( listKeyIndex.value() ); // 위에서 더했으면 반드시 있다
        for ( const int32 keyIndex : listKey._listChild )
        {
            const CatalogXMLElement& keyElement = draft.getParsed().getElement( keyIndex );
            float32                  keyTime    = 0.0f;
            float32                  keyValue   = 0.0f;
            const bool               bRead      = Internal::readFloat( keyElement, "_time", keyTime ) && Internal::readFloat( keyElement, "_value", keyValue );
            if ( bRead && keyTime + Internal::kNewKeyTimeStep > time )
            {
                time  = keyTime + Internal::kNewKeyTimeStep;
                value = keyValue;
            }
        }
        StringBuilder<constant::buffer::kMax32> timeText;
        StringBuilder<constant::buffer::kMax32> valueText;
        timeText.append( time );
        valueText.append( value );
        vector<CatalogXMLNewAttribute> listAttribute;
        listAttribute.push_back( CatalogXMLNewAttribute{ "_time", string{ timeText.view() } } );
        listAttribute.push_back( CatalogXMLNewAttribute{ "_value", string{ valueText.view() } } );
        listAttribute.push_back( CatalogXMLNewAttribute{ "_interpolation", "Linear" } );
        if ( draft.addChild( listKeyIndex.value(), kKeyElementName, listAttribute ) == false )
        {
            inoutDocument.setError( draft.getError() );
            return false;
        }
        return inoutDocument.replaceTextChecked( draft.getText() );
    }

    bool CatalogCurve::applyEditedCurve( CatalogDocument& inoutDocument, int32 curveElementIndex, const FloatCurve& edited )
    {
        using Internal                      = CatalogCurveModelInternal;
        const CatalogXMLText& parsed        = inoutDocument.getParsed();
        const bool            bInvalidCurve = parsed.isParsed() == false || curveElementIndex < 0 || static_cast<size_t>( curveElementIndex ) >= parsed.getElements().size();
        if ( bInvalidCurve )
        {
            inoutDocument.setError( "the curve element does not exist" );
            return false;
        }
        // 곡선의 키는 부모 아래 곡선 모으기와 같은 길로 읽는다(읽지 못한 키 표시까지 같다).
        vector<CatalogCurve>  listSibling;
        const optional<int32> curveParent = parsed.getElement( curveElementIndex )._parent;
        if ( curveParent.has_value() )
            collectCurves( parsed, *curveParent, listSibling );
        const CatalogCurve* pCurve = nullptr;
        for ( const CatalogCurve& sibling : listSibling )
        {
            if ( sibling._elementIndex == curveElementIndex )
                pCurve = &sibling;
        }
        if ( pCurve == nullptr )
        {
            inoutDocument.setError( "the element is not a curve (it has no _listKey)" );
            return false;
        }
        const CatalogCurve& curve = *pCurve;
        // 읽은 키를 시각 순으로 — `makeFloatCurve` 가 편집기에 준 순서와 같다(같은 시각은 문서 순서).
        vector<const CatalogCurveKey*> listReadKey;
        for ( const CatalogCurveKey& key : curve._listKey )
        {
            if ( key._bValid )
                listReadKey.push_back( &key );
        }
        VectorUtil::sort<SortStability::Stable>( listReadKey, []( const CatalogCurveKey* pLeft, const CatalogCurveKey* pRight )
        { return pLeft->_time < pRight->_time; } );

        CommandStack    draftStack{ UndoBufferLimit::makeDraft() };
        CatalogDocument draft{ draftStack };
        (void)draft.load( inoutDocument.getText() ); // 위에서 훑어진 글이다
        const auto writeNumber = []( float32 value )
        {
            StringBuilder<constant::buffer::kMax32> text;
            text.append( value );
            return string{ text.view() };
        };
        const size_t sharedCount = MathUtil::min( listReadKey.size(), edited._listKey.size() );
        for ( size_t keyIndex = 0; keyIndex < sharedCount; ++keyIndex )
        {
            // 칸 값만 고치므로 원소 번호는 그대로다.
            const FloatCurveKey& key     = edited._listKey[keyIndex];
            const int32          element = listReadKey[keyIndex]->_elementIndex;
            const bool           bSet    = draft.setCell( element, "_time", writeNumber( key._time ) ) && draft.setCell( element, "_value", writeNumber( key._value ) ) &&
                              draft.setCell( element, "_interpolation", Internal::getInterpolationName( key._interpolation ) );
            if ( bSet == false )
            {
                inoutDocument.setError( draft.getError() );
                return false;
            }
        }
        if ( edited._listKey.size() > listReadKey.size() )
        {
            optional<int32> listKeyIndex = Internal::findChildNamed( draft.getParsed(), draft.getParsed().getElement( curve._elementIndex ), kKeyListName );
            if ( listKeyIndex.has_value() == false && draft.addChild( curve._elementIndex, kKeyListName, {} ) )
                listKeyIndex = Internal::findChildNamed( draft.getParsed(), draft.getParsed().getElement( curve._elementIndex ), kKeyListName );
            for ( size_t keyIndex = sharedCount; keyIndex < edited._listKey.size() && listKeyIndex.has_value(); ++keyIndex )
            {
                const FloatCurveKey&           key = edited._listKey[keyIndex];
                vector<CatalogXMLNewAttribute> listAttribute;
                listAttribute.push_back( CatalogXMLNewAttribute{ "_time", writeNumber( key._time ) } );
                listAttribute.push_back( CatalogXMLNewAttribute{ "_value", writeNumber( key._value ) } );
                listAttribute.push_back( CatalogXMLNewAttribute{ "_interpolation", Internal::getInterpolationName( key._interpolation ) } );
                // 더한 키는 목록 끝이다 — 곡선 · 목록 원소는 그보다 앞이라 번호가 그대로다.
                if ( draft.addChild( *listKeyIndex, kKeyElementName, listAttribute ) == false )
                {
                    inoutDocument.setError( draft.getError() );
                    return false;
                }
            }
            if ( listKeyIndex.has_value() == false )
            {
                inoutDocument.setError( draft.getError() );
                return false;
            }
        }
        // 남는 키는 뒤 원소부터 지운다 — 앞 원소의 번호가 당겨지지 않는다.
        vector<int32> listRemoved;
        for ( size_t keyIndex = sharedCount; keyIndex < listReadKey.size(); ++keyIndex )
        {
            listRemoved.push_back( listReadKey[keyIndex]->_elementIndex );
        }
        VectorUtil::sort( listRemoved, []( int32 left, int32 right )
        { return left > right; } );
        for ( const int32 element : listRemoved )
        {
            if ( draft.removeRow( element ) == false )
            {
                inoutDocument.setError( draft.getError() );
                return false;
            }
        }
        if ( draft.getText() == inoutDocument.getText() )
            return false; // 같은 자리에 놓았다 — 되돌리기를 쌓지 않는다
        return inoutDocument.replaceTextChecked( draft.getText() );
    }
} // namespace sw::editor
