// WireBytesTest — 넷 메시지 본문(`NetMessageBodyDesc`)과 영속 레코드(`ServiceRecordTable`)의 바이트를 형식마다 견본 하나로 고정한다.
// 형식 목록은 손으로 적지 않는다: 메시지는 Source 의 선언을 훑고 레코드는 코덱이 스스로 올린 목록(`DurableRecordType`)을 쓴다. 그래서 더한 형식은 스냅숏에 없어 진다.
// 배치를 일부러 바꿨으면 `App --test --update-snapshots --test-filter=WireBytesTest.*` 로 다시 뜨고 diff 를 읽는다.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Format/DurableRecordType.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/WireBytesTestUtil.h"

#include <limits>
#include <type_traits>

SW_TEST_FILE_BEGIN( TestWireBytes )

using namespace sw;

namespace
{
    /**
     * @brief 저장되는 칸을 선언 차례로 늘어나는 수로 채우고, 채운 값을 `{ 이름=값 … }` 글로 적습니다.
     * @details 글을 바이트와 함께 고정하는 까닭: 같은 형식의 두 칸이 자리를 바꾸면 바이트는 그대로이고 글만 달라진다.
     */
    class WireSample
    {
    public:
        explicit WireSample( const TypeRegistry& registry )
            : _registry{ registry }
            , _text{}
            , _lastNumber{ 0 }
        {
        }

        /** @brief @p pObject(형식 @p type)의 칸을 모두 채웁니다. 채울 줄 모르는 형식의 칸이 있으면 이름을 적고 확인이 진다. */
        void fillObject( const TypeInfo& type, void* pObject )
        {
            _text.append( "{" );
            for ( const PropertyInfo& prop : type.getProperties() )
            {
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::NoSave ) )
                    continue;
                _text.appendFormat( " %#=", prop._name.view() );
                const PropertyAllowedRange range = prop.computeAllowedRange( pObject );
                if ( prop._bIsBitField == SW_TRUE )
                {
                    const bool bFilled = prop.writeBitFieldSilently( pObject, true );
                    SW_EXPECT_TRUE( bFilled );
                    _text.append( "true" );
                }
                else if ( prop._bIsContainer == SW_TRUE )
                {
                    fillContainer( prop, range, prop.getRawPointer( pObject ) );
                }
                else
                {
                    fillValue( prop, prop.resolveValueTypes( _registry ), prop._typeName, range, prop.getRawPointer( pObject ) );
                }
            }
            _text.append( " }" );
        }

        string_view getText() const { return _text.view(); }

    private:
        static constexpr uint32 kListElementCount = 2; ///< 원소 둘이라야 원소 사이 간격도 바이트에 남는다
        static constexpr uint32 kBitsetSize       = 5;
        static constexpr uint32 kRangeStepCount   = 7;

        /** @brief 목록은 원소 둘(`MaxCount` 가 작으면 그만큼), 고정 배열 · 열거 맵은 있는 칸 전부를 채웁니다. */
        void fillContainer( const PropertyInfo& prop, const PropertyAllowedRange& range, void* pContainer )
        {
            const NestedContainerInfo&       container = prop._container;
            const ReflectValueTypeInfo       types     = prop.resolveElementTypes( _registry );
            const ISequenceContainerWrapper* pSequence = prop.findStateSequence();
            const bool                       bFlat     = container._pWrapper != nullptr && container._pElementNested == nullptr;
            const IMapContainerWrapper*      pMap      = bFlat ? container._pWrapper->asMap() : nullptr;
            _text.append( "[" );
            if ( pSequence != nullptr )
            {
                if ( pSequence->isFixedSize() == false )
                {
                    const uint32 maxCount     = prop._metadata->_maxCount;
                    const bool   bOnlyOne     = pSequence->isOptional() || maxCount == 1;
                    const uint32 elementCount = bOnlyOne ? 1u : kListElementCount;
                    pSequence->clear( pContainer );
                    for ( uint32 index = 0; index < elementCount; ++index )
                    {
                        pSequence->addDefaultElement( pContainer );
                    }
                }
                for ( size_t index = 0; index < pSequence->getSize( pContainer ); ++index )
                {
                    _text.append( " " );
                    fillValue( prop, types, container._elementTypeName, range, pSequence->getElement( pContainer, index ) );
                }
            }
            else if ( pMap != nullptr && pMap->isFixedSize() )
            {
                pMap->forEachMutable( pContainer, SW_DELEGATE_LAMBDA( MapForEachMutableDelegate, [this, &prop, &types, &range]( const void*, void* pMapValue )
                {
                    _text.append( " " );
                    fillValue( prop, types, prop._container._elementTypeName, range, pMapValue );
                } ) );
            }
            else
            {
                expectFilled( prop, prop._typeName, false );
            }
            _text.append( " ]" );
        }

        void fillValue( const PropertyInfo& prop, const ReflectValueTypeInfo& types, const hashed_string& typeName, const PropertyAllowedRange& range, void* pValue )
        {
            if ( const TypeInfo* pStruct = types.findStructType() )
            {
                fillObject( *pStruct, pValue );
                return;
            }
            if ( types._pEnum != nullptr )
            {
                const int64 value = takeEnumerator( *types._pEnum );
                types._pEnum->writeValueToMemory( pValue, value );
                _text.append( types._pEnum->toString( value ) );
                return;
            }
            if ( types._builtinIndex != ReflectBuiltinIndex::kNone )
            {
                expectFilled( prop, typeName, fillBuiltin( prop, types._builtinIndex, range, pValue ) );
                _text.append( ReflectBuiltinInfo::formatBuiltin( types._builtinIndex, pValue ) );
                return;
            }
            const bool bBitset = typeName == hashed_string( "DynamicBitset" ); // 내장 표에도 형식 표에도 없는 값 형식이다
            expectFilled( prop, typeName, bBitset );
            if ( bBitset )
                fillBitset( *static_cast<DynamicBitset*>( pValue ) );
        }

        [[nodiscard]] bool fillBuiltin( const PropertyInfo& prop, const ReflectBuiltinIndex builtinIndex, const PropertyAllowedRange& range, void* pValue )
        {
            if ( prop.isNumber( builtinIndex ) )
                return prop.writeNumber( builtinIndex, pValue, takeNumber( range ) );
            switch ( builtinIndex )
            {
                case ReflectBuiltinIndex::kbool:
                {
                    *static_cast<bool*>( pValue ) = true;
                    return true;
                }
                case ReflectBuiltinIndex::kstring:
                {
                    *static_cast<string*>( pValue ) = makeSampleText().c_str();
                    return true;
                }
                case ReflectBuiltinIndex::khashed_string:
                {
                    *static_cast<hashed_string*>( pValue ) = hashed_string( makeSampleText().c_str() );
                    return true;
                }
                case ReflectBuiltinIndex::kUnixMilliseconds:
                {
                    *static_cast<UnixMilliseconds*>( pValue ) = UnixMilliseconds{ static_cast<int64>( takeNumber( range ) ) };
                    return true;
                }
                default:
                {
                    // 벡터 · 쿼터니언은 성분마다 같은 범위다
                    return ReflectBuiltinInfo::visitStateComponents( builtinIndex, pValue, [&]( auto& component )
                    { component = static_cast<std::decay_t<decltype( component )>>( takeNumber( range ) ); } );
                }
            }
        }

        void fillBitset( DynamicBitset& outValue )
        {
            outValue = DynamicBitset( kBitsetSize );
            outValue.set( takeOrdinal() % kBitsetSize );
            _text.append( outValue.to_string() );
        }

        /** @brief 1 부터 늘어나는 수입니다. 가장 좁은 정수(int8)에도 담기게 되돌아간다. */
        uint32 takeOrdinal()
        {
            _lastNumber = _lastNumber % static_cast<uint32>( std::numeric_limits<int8>::max() ) + 1;
            return _lastNumber;
        }

        /** @brief 늘어나는 수이고, 범위 밖이면 범위 안으로 옮긴 수입니다. */
        float64 takeNumber( const PropertyAllowedRange& range )
        {
            const uint32  ordinal = takeOrdinal();
            const float64 number  = static_cast<float64>( ordinal );
            if ( range.contains( number ) )
                return number;
            if ( range._bHasMin && range._bHasMax )
            {
                // 위 경계에서 너비의 1/4 안쪽까지다 — 0 이 든 좁은 정수 범위([0, 1] · [-1, 1])도 기본값 0 이 되지 않는다
                const float64 distanceRatio = static_cast<float64>( ordinal % kRangeStepCount + 1 ) / static_cast<float64>( kRangeStepCount * 4 + 1 );
                return range._max - ( range._max - range._min ) * distanceRatio;
            }
            return range._bHasMin ? range._min + number : range._max - number;
        }

        /** @brief 되도록 첫 열거자(대개 기본값)가 아닌 유효한 열거자의 값입니다. */
        int64 takeEnumerator( const EnumInfo& info )
        {
            const uint32 ordinal = takeOrdinal();
            vector<int64> listValue;
            for ( const EnumInfo::EnumeratorInfo& enumerator : info._listEnumerator )
            {
                if ( info.isValidValue( enumerator._value ) )
                    listValue.push_back( enumerator._value );
            }
            SW_EXPECT_TRUE_MSG( listValue.empty() == false, info._fullyQualifiedName.c_str() );
            if ( listValue.empty() )
                return 0;
            return listValue.size() == 1 ? listValue.front() : listValue[1 + ordinal % ( listValue.size() - 1 )];
        }

        fixed_string<constant::buffer::kMax32> makeSampleText()
        {
            fixed_string<constant::buffer::kMax32> text;
            formatstring( text, "sample%#", takeOrdinal() );
            return text;
        }

        static void expectFilled( const PropertyInfo& prop, const hashed_string& typeName, const bool bFilled )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message, "칸 %# 의 형식 %# 에 견본 값을 넣지 못했다 - TestWireBytes.cpp 의 WireSample 에 더한다", prop._name.view(), typeName.view() );
            SW_EXPECT_TRUE_MSG( bFilled, message.c_str() );
        }

    private:
        const TypeRegistry&                      _registry;
        StringBuilder<constant::buffer::kMax1024> _text;
        uint32                                   _lastNumber;
    };

    struct WireBytesTestInternal
    {
        using WriteFunction = bool ( * )( const TypeInfo& type, const void* pObject, vector<uint8>& outBytes );

        /** @brief 스냅숏의 한 묶음(이름 · 견본 · 바이트)을 @p outListEntry 에 더합니다. */
        static void addEntry( const string_view name, const TypeInfo& type, const WriteFunction pWrite, vector<string>& outListEntry )
        {
            const ReflectedInstance instance = ReflectedInstance::create( type );
            SW_EXPECT_TRUE_MSG( instance.isValid(), type._fullyQualifiedName.c_str() );
            if ( instance.isValid() == false )
                return;
            WireSample sample{ engine::EngineScopeUtil::getSubsystem<TypeRegistry>() };
            sample.fillObject( type, instance.get() );
            vector<uint8> bytes;
            const bool    bWritten = pWrite( type, instance.get(), bytes );
            SW_EXPECT_TRUE_MSG( bWritten, type._fullyQualifiedName.c_str() );
            StringBuilder<constant::buffer::kMax1024> entry;
            entry.appendFormat( "%#\n  type=%#\n  sample=%#\n  bytes=%#\n", name, type._fullyQualifiedName.view(), sample.getText(), HexUtil::encodeBytes( bytes.data(), bytes.size() ) );
            outListEntry.push_back( entry.toString() );
        }

        /** @brief @p text 의 `NetMessageBodyDesc<struct 이름표, 번호, 방향, 채널, 본문>` 선언마다 묶음을 더합니다. 주석의 예시는 뺀다. */
        static void collectMessages( const string_view text, vector<string>& outListEntry )
        {
            static constexpr string_view kDeclaration   = "BodyDesc<struct ";
            static constexpr size_t      kArgumentCount = 5;
            for ( size_t position = text.find( kDeclaration ); position != string_view::npos; position = text.find( kDeclaration, position + 1 ) )
            {
                const size_t      lineBreak  = text.rfind( '\n', position );
                const size_t      lineStart  = lineBreak == string_view::npos ? 0 : lineBreak + 1;
                const string_view linePrefix = StringUtil::trim( text.substr( lineStart, position - lineStart ) );
                if ( StringUtil::startsWith( linePrefix, "*" ) || StringUtil::startsWith( linePrefix, "//" ) )
                    continue;
                const size_t              argumentStart = position + kDeclaration.size();
                const size_t              argumentEnd   = MathUtil::min( text.find( '>', argumentStart ), text.size() );
                const string_view         argumentText  = text.substr( argumentStart, argumentEnd - argumentStart );
                const vector<string_view> listArgument  = StringUtil::split( argumentText, ",", StringUtil::kSplitTrimDropEmpty );
                const TypeInfo*           pBodyType     = nullptr;
                if ( listArgument.size() == kArgumentCount )
                    pBodyType = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( hashed_string( listArgument.back() ) );
                SW_EXPECT_TRUE_MSG( pBodyType != nullptr, argumentText ); // 선언 꼴이 바뀌었거나 그 모듈이 실리지 않았다
                if ( pBodyType != nullptr )
                    addEntry( listArgument.front(), *pBodyType, &test::WireBytesTestUtil::writeBody, outListEntry );
            }
        }
    };
} // namespace

/** @brief [WireBytesTest] Source 가 선언한 모든 넷 메시지 본문의 바이트가 기록한 그대로다 */
SW_TEST_CASE( WireBytesTest, MessageBodiesKeepTheirBytes )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 NetSimulation 모듈을 싣지 않아 메시지가 모자란다(같은 바이트를 App 이 확인한다)" );
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( ProcessRoots::get()._project.join( "Source" ), "", listFile, ScanDepth::Recursive ) );
    vector<string> listEntry;
    for ( const AbsolutePath& filePath : listFile )
    {
        const bool bCode = PathUtil::hasExtension( filePath.str(), ".h" ) || PathUtil::hasExtension( filePath.str(), ".cpp" );
        if ( bCode == false )
            continue;
        string text;
        SW_REQUIRE_TRUE_MSG( FileUtil::readTextFile( filePath, text ).has_value(), filePath.str() );
        WireBytesTestInternal::collectMessages( text, listEntry );
    }
    SW_REQUIRE_TRUE( listEntry.empty() == false );
    VectorUtil::sort( listEntry );
    SW_EXPECT_SNAPSHOT( "messages", StringUtil::join( listEntry, "\n" ) );
}

/** @brief [WireBytesTest] 저장소 표가 싣는 모든 영속 레코드의 바이트(판 머리 포함)가 기록한 그대로다 */
SW_TEST_CASE( WireBytesTest, DurableRecordsKeepTheirBytes )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "전용 서버는 Admin 모듈을 싣지 않아 레코드가 모자란다(같은 바이트를 App 이 확인한다)" );
    vector<string> listEntry;
    DurableRecordType::forEach( [&listEntry]( const TypeInfo& type )
    { WireBytesTestInternal::addEntry( type._fullyQualifiedName.view(), type, &test::WireBytesTestUtil::writeRecord, listEntry ); } );
    SW_REQUIRE_TRUE( listEntry.empty() == false );
    VectorUtil::sortUnique( listEntry ); // 모듈 둘이 같은 레코드의 코덱을 가지면 두 번 올라온다
    SW_EXPECT_SNAPSHOT( "records", StringUtil::join( listEntry, "\n" ) );
}

SW_TEST_FILE_END()
