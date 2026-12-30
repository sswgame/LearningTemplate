#include "pch.h"

#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/JSON/RawJSONText.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/ReflectedAny.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Gameplay/Behavior/AttributeName.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct SerializeContextInternal
        {
            /**
             * @brief 공백을 자르고 큰따옴표를 벗깁니다. 이름 칸(`hashed_string`)용입니다 - 이름의 앞뒤 공백은 값이 아니다.
             * @details 글 칸은 `StringUtil::trimQuotes` 만 쓴다(끝 공백도 값이라 왕복이 고정점이어야 한다).
             */
            static string_view unquote( string_view stringView )
            {
                return StringUtil::trimQuotes( StringUtil::trim( stringView ) );
            }

            template <typename T>
            static void writeBuiltinBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                ByteWriter{ listBuffer }.writePod( *static_cast<const T*>( pPointer ) );
            }

            template <typename T>
            [[nodiscard]] static bool readBuiltinBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                if ( offset > size || sizeof( T ) > size - offset )
                    return false;
                // bool 은 바이트를 그대로 옮기지 않는다. 0 · 1 이 아닌 바이트(망가진 파일)를 memcpy 하면 값이 정의되지 않는 bool 이 되고,
                // 컴파일러는 그것을 2 로 쓰거나 `b` 와 `b == true` 를 다르게 본다.
                if constexpr ( std::is_same_v<T, bool> )
                {
                    *static_cast<bool*>( pPointer ) = pData[offset] != 0;
                }
                else if constexpr ( std::is_floating_point_v<T> )
                {
                    // 텍스트 읽기(`parseFloat`)와 `Archive::operator>>` 가 NaN · 무한대를 거절한다 — 바이너리 칸만 지나가면 형식에 따라 값의 규칙이 달라진다.
                    T value{};
                    Memory::copy( &value, pData + offset, sizeof( T ) );
                    if ( MathUtil::isFinite( value ) == false )
                        return false;
                    *static_cast<T*>( pPointer ) = value;
                }
                else if constexpr ( ReflectBuiltinTraitTable::get( ReflectBuiltinOf<T>::kIndex )._layout == ReflectBuiltinLayout::Float32 ||
                                    ReflectBuiltinTraitTable::get( ReflectBuiltinOf<T>::kIndex )._layout == ReflectBuiltinLayout::Angle )
                {
                    // 벡터 · 행렬 · 색 · 각도 성분마다 거절한다 — `Archive::operator>>( float3& )` 와 같은 규칙이다(Layout 이 none 인 압축 형식은 비트 그대로).
                    constexpr size_t kCount = sizeof( T ) / sizeof( float32 );
                    static_assert( sizeof( T ) % sizeof( float32 ) == 0, "f32 · angle Layout 은 float32 멤버만 둔다" );
                    float32 arrComponent[kCount];
                    Memory::copy( arrComponent, pData + offset, sizeof( T ) );
                    for ( size_t index = 0; index < kCount; ++index )
                    {
                        if ( MathUtil::isFinite( arrComponent[index] ) == false )
                            return false;
                    }
                    Memory::copy( pPointer, arrComponent, sizeof( T ) );
                }
                else
                {
                    Memory::copy( pPointer, pData + offset, sizeof( T ) );
                }
                offset += sizeof( T );
                return true;
            }

            static void writeStringBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                ByteWriter writer{ listBuffer };
                writer.writeString( *static_cast<const string*>( pPointer ) );
            }

            [[nodiscard]] static bool readStringBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                ByteReader reader{ pData, size };
                if ( reader.skipBytes( offset ) == false )
                    return false;
                string text = reader.readString(); // 실패하면 칸을 건드리지 않는다 — 읽은 뒤에만 옮긴다
                if ( reader.hasFailed() )
                    return false;
                *static_cast<string*>( pPointer ) = std::move( text );
                offset                            = reader.getOffset();
                return true;
            }

            static void writeHashedStringBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                ByteWriter writer{ listBuffer };
                writer.writeString( static_cast<const hashed_string*>( pPointer )->c_str() );
            }

            [[nodiscard]] static bool readHashedStringBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                ByteReader reader{ pData, size };
                if ( reader.skipBytes( offset ) == false )
                    return false;
                string_view text;
                text = reader.readStringView();
                if ( reader.hasFailed() )
                    return false;
                *static_cast<hashed_string*>( pPointer ) = hashed_string( text.data(), static_cast<uint32>( text.size() ) );
                offset                                   = reader.getOffset();
                return true;
            }

            static void writeAtomicBoolBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                const uint8 flag = static_cast<const reflected_atomic<bool>*>( pPointer )->load() ? 1 : 0;
                listBuffer.push_back( flag );
            }

            [[nodiscard]] static bool readAtomicBoolBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                if ( offset >= size )
                    return false;
                static_cast<reflected_atomic<bool>*>( pPointer )->store( pData[offset] != 0 );
                offset += sizeof( uint8 );
                return true;
            }

            /**
             * @brief 선언된 이름 칸(`TagID` · `FlagName` · `AttributeName`)의 글을 @p TName 으로 풉니다. 빈 글은 빈 이름이고, 선언되지 않은 이름은 실패다.
             * @details 빈 이름으로 읽으면 오타가 "없음" 으로 조용히 남는다. 그 형식의 표(`TName::Registry`)의 `resolve` 가 이름과 함께 오류를 남긴다.
             */
            template <typename TName>
            [[nodiscard]] static bool tryResolveDeclaredName( string_view text, string_view sourceName, TName& outName )
            {
                if ( text.empty() )
                {
                    outName = TName{};
                    return true;
                }
                const expected<TName> declared = TName::Registry::resolve( text, sourceName );
                if ( declared.has_value() == false )
                    return false;
                outName = *declared;
                return true;
            }

            template <typename TName>
            static void writeDeclaredNameBinary( const void* pPointer, vector<uint8>& listBuffer )
            {
                const TName& name = *static_cast<const TName*>( pPointer );
                ByteWriter   writer{ listBuffer };
                writer.writeString( name.isValid() ? name.getString() : "" );
            }

            template <typename TName>
            [[nodiscard]] static bool readDeclaredNameBinary( void* pPointer, const uint8* pData, size_t size, size_t& offset )
            {
                ByteReader reader{ pData, size };
                if ( reader.skipBytes( offset ) == false )
                    return false;
                const string_view text = reader.readStringView();
                if ( reader.hasFailed() || tryResolveDeclaredName<TName>( text, "binary name field", *static_cast<TName*>( pPointer ) ) == false )
                    return false;
                offset = reader.getOffset();
                return true;
            }

            template <typename TName>
            static string writeDeclaredNameText( const void* pPointer )
            {
                const TName& name = *static_cast<const TName*>( pPointer );
                return name.isValid() ? string( name.getString() ) : string{};
            }

            template <typename TName>
            [[nodiscard]] static bool readDeclaredNameText( void* pPointer, string_view stringView )
            {
                return tryResolveDeclaredName<TName>( unquote( stringView ), "name field", *static_cast<TName*>( pPointer ) );
            }

            /** @brief 선언된 이름 형식 @p TName 의 글 · 바이너리 처리기를 @p typeName 으로 둡니다. 태그와 플래그가 같은 읽기 규칙을 쓴다. */
            template <typename TName>
            static void registerDeclaredNameHandlers( SerializeContext& context, const hashed_string& typeName )
            {
                context.registerBinaryHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::BinaryWriteFunction, &writeDeclaredNameBinary<TName> ),
                                               SW_DELEGATE_FUNCTION( SerializeContext::BinaryReadFunction, &readDeclaredNameBinary<TName> ) );
                context.registerTextHandler( typeName, SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFunction, &writeDeclaredNameText<TName> ),
                                             SW_DELEGATE_FUNCTION( SerializeContext::TextReadFunction, &readDeclaredNameText<TName> ) );
            }

            static string writeBoolText( const void* pPointer ) { return *static_cast<const bool*>( pPointer ) ? "true" : "false"; }

            // 불리언 글이 아니면 실패다(값은 그대로) — "ture" 가 조용히 false 가 되지 않게. 읽는 쪽이 고아 · 실패로 알린다.
            [[nodiscard]] static bool readBoolText( void* pPointer, string_view stringView ) { return StringUtil::tryParseBool( stringView, *static_cast<bool*>( pPointer ) ); }

            static string writeAtomicBoolText( const void* pPointer ) { return static_cast<const reflected_atomic<bool>*>( pPointer )->load() ? "true" : "false"; }

            [[nodiscard]] static bool readAtomicBoolText( void* pPointer, string_view stringView )
            {
                bool bValue = false;
                if ( StringUtil::tryParseBool( stringView, bValue ) == false )
                    return false;
                static_cast<reflected_atomic<bool>*>( pPointer )->store( bValue );
                return true;
            }

            /**
             * @brief 칸 이름이 없는 시간 길이 글은 단위를 붙인 정수 나노초(`1500000ns`)입니다. 단위 없는 수는 거절한다 — 몇 단위인지 짐작하지 않는다.
             * @details JSON · XML 의 칸은 이 처리기 대신 칸의 `Units` 로 읽고 쓴다(`PropertySerializer::readKeyUnitDuration`).
             */
            static string writeDurationText( const void* pPointer )
            {
                StringBuilder<constant::buffer::kMax64> text;
                text.appendFormat( "%#ns", static_cast<const Duration*>( pPointer )->toNanoseconds() );
                return text.toString();
            }

            [[nodiscard]] static bool readDurationText( void* pPointer, string_view stringView )
            {
                string_view text = unquote( stringView );
                if ( StringUtil::endsWith( text, "ns" ) == false )
                    return false;
                text.remove_suffix( 2 );
                int64 nanoseconds{ 0 };
                if ( StringUtil::parseInt64( text, nanoseconds ) == false )
                    return false;
                *static_cast<Duration*>( pPointer ) = Duration::fromNanoseconds( nanoseconds );
                return true;
            }

            /**
             * @brief 시각 글은 틱 수 정수입니다(`1700000000000`). int64 칸과 같은 글이라 int64 에서 시각 형식으로 옮긴 칸의 JSON · XML 이 그대로 읽힌다.
             * @details 단위는 형식(`UnixMilliseconds` · `MonotonicNanoseconds`)이 든다 — 칸의 `Units` 로 고르는 길(`readKeyUnitDuration`)은 시간 길이에만 있다.
             */
            template <typename T>
            static string writeTimePointText( const void* pPointer )
            {
                return sw::to_string( static_cast<const T*>( pPointer )->count() );
            }

            template <typename T>
            [[nodiscard]] static bool readTimePointText( void* pPointer, string_view stringView )
            {
                int64 count{ 0 };
                if ( parseScalarValue<int64>( stringView, count ) == false )
                    return false;
                *static_cast<T*>( pPointer ) = T{ count };
                return true;
            }

            template <typename T>
            static void registerTimePointTextHandler( SerializeContext& context, const ReflectBuiltinIndex builtinIndex )
            {
                context.registerTextHandler( ReflectBuiltinInfo::getBuiltinTypeName( builtinIndex ), SW_DELEGATE_FUNCTION( SerializeContext::TextWriteFunction, &writeTimePointText<T> ),
                                             SW_DELEGATE_FUNCTION( SerializeContext::TextReadFunction, &readTimePointText<T> ) );
            }

            /**
             * @brief 글 칸을 씁니다. 읽기가 양끝 큰따옴표 한 쌍을 벗기므로, 값 자체가 큰따옴표로 감싸여 있으면(JSON 글 값 `"BC1"` 등) 한 쌍을 더 씌워 왕복이 고정점이 되게 한다.
             */
            static string writeStringText( const void* pPointer )
            {
                const string& text = *static_cast<const string*>( pPointer );
                if ( StringUtil::trimQuotes( text ).size() != text.size() )
                {
                    StringBuilder<constant::buffer::kMax256> quoted;
                    quoted.appendFormat( "\"%#\"", text );
                    return quoted.toString();
                }
                return string( text.c_str() );
            }

            [[nodiscard]] static bool readStringText( void* pPointer, string_view stringView )
            {
                const string_view text = StringUtil::trimQuotes( stringView );
                if ( ValueSerializer::allowsTextField( text ) == false )
                    return false;
                *static_cast<string*>( pPointer ) = string( text );
                return true;
            }

            // 빈 이름은 빈 글이다(`view()`) — 표시 글 "None"(`toString`)을 쓰면 글을 직접 읽는 쪽(`_base` · `_parentEvent`)이 그것을 이름으로 본다.
            static string writeHashedStringText( const void* pPointer )
            {
                return string( static_cast<const hashed_string*>( pPointer )->view() );
            }

            [[nodiscard]] static bool readHashedStringText( void* pPointer, string_view stringView )
            {
                const string_view sv = unquote( stringView );
                if ( ValueSerializer::allowsTextField( sv ) == false )
                    return false;
                *static_cast<hashed_string*>( pPointer ) = hashed_string( sv.data(), static_cast<uint32>( sv.size() ) );
                return true;
            }

            static string writeSlotHandleText( const void* pPointer )
            {
                const uint64 packed = static_cast<const SlotHandle*>( pPointer )->getPacked();
                return sw::to_string( packed );
            }

            [[nodiscard]] static bool readSlotHandleText( void* pPointer, string_view stringView )
            {
                uint64 packed{ 0 };
                if ( StringUtil::parseUint64( StringUtil::trim( stringView ), packed, StringUtil::kDecimalBase ) == false )
                    return false;
                *static_cast<SlotHandle*>( pPointer ) = SlotHandle::fromPacked( packed );
                return true;
            }

            template <typename T>
            static void registerBuiltinBinary( SerializeContext& context, const utf8* pName )
            {
                constexpr bool bSkippedBuiltInType = std::is_same_v<T, string> || std::is_same_v<T, hashed_string> ||
                                                     std::is_same_v<T, reflected_atomic<bool>> || std::is_same_v<T, TagID>;
                // 이른 return 으로 쓰면 아래 줄이 그대로 인스턴스화된다(`writePod<string>` 이 단언에 걸린다) — 등록을 if constexpr 갈래 안에 둔다.
                if constexpr ( bSkippedBuiltInType == false )
                {
                    context.registerBinaryHandler( hashed_string( pName ), SW_DELEGATE_FUNCTION( SerializeContext::BinaryWriteFunction, &writeBuiltinBinary<T> ),
                                                   SW_DELEGATE_FUNCTION( SerializeContext::BinaryReadFunction, &readBuiltinBinary<T> ) );
                }
            }

            /**
             * @brief 필드 타입의 범위를 넘는 정수 글자를 거절합니다. 값은 그대로 둡니다(대개 멤버 초기값) — 읽는 쪽이 orphan 으로 남기거나 실패로 알립니다.
             * @details 64 비트로 읽은 뒤 잘라 넣으면 "300" 이 uint8 44, "4000000000" 이 int32 음수가 된다. 쓰는 쪽은 늘 범위 안의 값을 적으므로
             *          왕복은 그대로다(모르는 enum 이름을 다루는 `ValueSerializer::parseTextValue` 와 같은 규칙).
             */
            static bool rejectOutOfRange( string_view token, size_t byteSize )
            {
                SW_LOG_WARNING_ID( "Serialization.IntegerOutOfRange", "'%#' is out of range for a %#-byte integer field - the field keeps its current value", token,
                                   static_cast<uint32>( byteSize ) );
                return false;
            }

            template <typename T>
            [[nodiscard]] static bool parseScalarValue( string_view token, T& outValue )
            {
                const string_view trimmed = StringUtil::trim( token );
                if ( trimmed.empty() )
                    return false;

                if constexpr ( std::is_floating_point_v<T> )
                {
                    if constexpr ( sizeof( T ) == sizeof( float32 ) )
                    {
                        float32 parsed{ 0.0f };
                        if ( StringUtil::parseFloat( trimmed, parsed ) == false )
                            return false;
                        outValue = static_cast<T>( parsed );
                    }
                    else
                    {
                        float64 parsed{ 0.0 };
                        if ( StringUtil::parseDouble( trimmed, parsed ) == false )
                            return false;
                        outValue = static_cast<T>( parsed );
                    }
                }
                else if constexpr ( std::is_unsigned_v<T> )
                {
                    uint64 parsed{ 0 };
                    if ( StringUtil::parseUint64( trimmed, parsed, StringUtil::kDecimalBase ) == false )
                        return false;
                    if ( parsed > static_cast<uint64>( std::numeric_limits<T>::max() ) )
                        return rejectOutOfRange( trimmed, sizeof( T ) );
                    outValue = static_cast<T>( parsed );
                }
                else
                {
                    int64 parsed{ 0 };
                    if ( StringUtil::parseInt64( trimmed, parsed, StringUtil::kDecimalBase ) == false )
                        return false;
                    if ( parsed < static_cast<int64>( std::numeric_limits<T>::min() ) || parsed > static_cast<int64>( std::numeric_limits<T>::max() ) )
                        return rejectOutOfRange( trimmed, sizeof( T ) );
                    outValue = static_cast<T>( parsed );
                }
                return true;
            }

            template <typename T>
            static void registerNumericTextHandler( SerializeContext& context, const hashed_string& typeName )
            {
                context.registerTextHandler(
                    typeName,
                    []( const void* pPointer )
                { return sw::to_string( *static_cast<const T*>( pPointer ) ); },
                    []( void* pPointer, string_view stringView ) -> bool
                {
                    return parseScalarValue<T>( stringView, *static_cast<T*>( pPointer ) );
                } );
            }

            /**
             * @brief 원소 @p kCount 개를 쉼표로 이은 글로 씁니다(`1,0.5,0`). 벡터 · 행렬 · 압축 타입의 글 처리기가 한 형식을 씁니다.
             * @details 행렬(16 칸)은 64 바이트에 담기지 않는다 — 칸 수에 맞는 버퍼를 고른다.
             */
            template <typename TElement, int32 kCount>
            static string writeNumberList( const TElement* pElement )
            {
                StringBuilder<( kCount > 4 ) ? constant::buffer::kMax512 : constant::buffer::kMax64> sb;
                for ( int32 axisIndex = 0; axisIndex < kCount; ++axisIndex )
                {
                    if ( axisIndex > 0 )
                        sb.append( ',' );
                    sb.append( pElement[axisIndex] );
                }
                return string{ sb.c_str(), sb.size() };
            }

            /**
             * @brief 쉼표나 공백으로 가른 글에서 원소 정확히 @p kCount 개를 읽습니다. 모자라거나 남거나 숫자가 아니면 false 이고 @p pOut 은 그대로입니다(다 읽은 뒤에만 씁니다).
             * @details 쓰기는 쉼표다(`writeNumberList`). 손으로 쓰는 데이터는 공백(`axis="0 0 1"`)도 흔해 읽기는 둘 다 받는다 — 벡터 글 문법이 엔진에 하나다(캐릭터 데이터 읽기와 같다).
             */
            template <typename TElement, int32 kCount>
            [[nodiscard]] static bool readNumberList( string_view stringView, TElement* pOut )
            {
                // 칸 수가 정확히 kCount 가 아니면(남거나 모자라면) 거절한다.
                // 쉼표가 있으면 쉼표로만 가른다 — 빈 칸(`1,2,3,`)은 칸 수 오류다. 쉼표가 없으면 공백으로 가른다.
                const bool                bComma    = stringView.find( ',' ) != string_view::npos;
                const vector<string_view> listToken = bComma ? StringUtil::split( stringView, "," ) : StringUtil::split( stringView, " ", StringUtil::kSplitTrimDropEmpty );
                if ( listToken.size() != static_cast<size_t>( kCount ) )
                    return false;
                TElement arrParsed[kCount]{};
                for ( int32 axisIndex = 0; axisIndex < kCount; ++axisIndex )
                {
                    if ( parseScalarValue<TElement>( StringUtil::trim( listToken[axisIndex] ), arrParsed[axisIndex] ) == false )
                        return false;
                }
                for ( int32 axisIndex = 0; axisIndex < kCount; ++axisIndex )
                {
                    pOut[axisIndex] = arrParsed[axisIndex];
                }
                return true;
            }

            template <typename TVec, typename TElement, int32 kCount>
            static void registerVectorTextHandler( SerializeContext& context, const hashed_string& typeName )
            {
                context.registerTextHandler(
                    typeName,
                    []( const void* pPointer )
                { return writeNumberList<TElement, kCount>( reinterpret_cast<const TElement*>( pPointer ) ); },
                    []( void* pPointer, string_view stringView )
                { return readNumberList<TElement, kCount>( stringView, reinterpret_cast<TElement*>( pPointer ) ); } );
            }

            /**
             * @brief 압축 타입(`ReflectBuiltins.xxx` 의 `packed` 줄)의 글 처리기를 둡니다. 형식은 성분 실수의 쉼표 목록(`0.5,1,0.25`)입니다.
             * @details 쓸 때는 `toFloats` 로 푼 값이 왕복에 안전한 자릿수로 나가고, 읽을 때는 범위를 넘는 성분을 거절합니다(정수 필드가 범위를 넘는 글을 거절하는 것과
             *          같다 — `unorm8` 에 "5" 가 말없이 1 이 되지 않는다). 거절하면 값은 그대로입니다. 한 번 푼 값은 다시 같은 비트가 됩니다(`PackedValueTraits` 의 예외 둘 제외).
             *          무한대 · NaN 글은 실수 읽기(`StringUtil::parseFloat`)가 유한한 값만 받으므로 `half` 의 무한대는 글로 왕복하지 못합니다(이진은 비트 그대로).
             */
            template <typename T>
            static void registerPackedTextHandler( SerializeContext& context, const utf8* pTypeName )
            {
                context.registerTextHandler(
                    hashed_string( pTypeName ),
                    []( const void* pPointer )
                {
                    const PackedFloats floats = PackedValueTraits<T>::toFloats( *static_cast<const T*>( pPointer ) );
                    return writeNumberList<float32, static_cast<int32>( PackedValueTraits<T>::kComponentCount )>( floats._arrValue );
                },
                    []( void* pPointer, string_view stringView )
                {
                    constexpr int32 kCount = static_cast<int32>( PackedValueTraits<T>::kComponentCount );
                    PackedFloats    floats{};
                    if ( readNumberList<float32, kCount>( stringView, floats._arrValue ) == false )
                        return false;
                    if ( floats.isInRange<T>() == false )
                    {
                        SW_LOG_WARNING_ID( "Serialization.PackedValueOutOfRange", "'%#' is out of range for a packed value - the field keeps its current value", StringUtil::trim( stringView ) );
                        return false;
                    }
                    *static_cast<T*>( pPointer ) = PackedValueTraits<T>::fromFloats( floats );
                    return true;
                } );
            }

            /** @brief 실수 칸을 쉼표로 잇는 글 처리기를 둡니다. 쿼터니언은 (x, y, z, w), 행렬은 행 우선 16 개입니다(스켈레톤 파일이 쓴다). */
            static void registerFloatVectorTextHandlers( SerializeContext& context )
            {
                static_assert( sizeof( quaternion ) == 4 * sizeof( float32 ) && sizeof( float4x4 ) == 16 * sizeof( float32 ), "칸이 빈틈 없이 이어져야 배열로 읽는다" );
                registerVectorTextHandler<float2, float32, 2>( context, hashed_string( hashed_string::PredefinedNameType::NameType_float2 ) );
                registerVectorTextHandler<float3, float32, 3>( context, hashed_string( hashed_string::PredefinedNameType::NameType_float3 ) );
                registerVectorTextHandler<float4, float32, 4>( context, hashed_string( hashed_string::PredefinedNameType::NameType_float4 ) );
                registerVectorTextHandler<quaternion, float32, 4>( context, hashed_string( hashed_string::PredefinedNameType::NameType_quaternion ) );
                registerVectorTextHandler<float4x4, float32, sizeof( float4x4 ) / sizeof( float32 )>( context, hashed_string( hashed_string::PredefinedNameType::NameType_float4x4 ) );
            }

            /** @brief 핸들(컴포넌트 · 게임 오브젝트)과 비트 목록의 텍스트 핸들러를 등록합니다. */
            static void registerHandleTextHandlers( SerializeContext& context )
            {
                context.registerTextHandler(
                    hashed_string( "ComponentHandle" ),
                    []( const void* pPointer )
                {
                    const ComponentHandle&                  handle = *static_cast<const ComponentHandle*>( pPointer );
                    StringBuilder<constant::buffer::kMax64> sb;
                    sb.append( handle.objectID() ).append( ':' ).append( handle.getComponentID() );
                    return string{ sb.c_str(), sb.size() };
                },
                    []( void* pPointer, string_view stringView )
                {
                    const string_view trimmed = StringUtil::trim( stringView );
                    const size_t      sep     = trimmed.find( ':' );
                    if ( sep == string_view::npos )
                        return false;
                    uint64 objectID{ 0 };
                    uint64 componentID{ 0 };
                    if ( StringUtil::parseUint64( trimmed.substr( 0, sep ), objectID, StringUtil::kDecimalBase ) == false ||
                         StringUtil::parseUint64( trimmed.substr( sep + 1 ), componentID, StringUtil::kDecimalBase ) == false )
                        return false;
                    *static_cast<ComponentHandle*>( pPointer ) =
                        ComponentHandle::makeOwned( objectID, componentID );
                    return true;
                } );

                context.registerTextHandler(
                    hashed_string( "GameObjectHandle" ),
                    []( const void* pPointer )
                { return sw::to_string( static_cast<const GameObjectHandle*>( pPointer )->value() ); },
                    []( void* pPointer, string_view stringView )
                {
                    uint64 value{ 0 };
                    if ( StringUtil::parseUint64( StringUtil::trim( stringView ), value, StringUtil::kDecimalBase ) == false )
                        return false;
                    *static_cast<GameObjectHandle*>( pPointer ) = GameObjectHandle::fromValue( value );
                    return true;
                } );

                // 비트 목록은 '0' · '1' 글 하나로 값째 쓰고 읽는다(맨 왼쪽이 가장 높은 비트, `DynamicBitset::to_string`). 원소 주소가 없으므로 컨테이너 래퍼를 쓰지 않는다.
                // 다른 글자가 섞이면 실패다(값은 그대로, `DynamicBitset::parse`).
                context.registerTextHandler(
                    hashed_string( "DynamicBitset" ),
                    []( const void* pPointer )
                { return static_cast<const DynamicBitset*>( pPointer )->to_string(); },
                    []( void* pPointer, string_view stringView )
                { return DynamicBitset::parse( SerializeContextInternal::unquote( stringView ), *static_cast<DynamicBitset*>( pPointer ) ); } );
            }
        };
    } // namespace

    struct SerializeContext::BuiltinHandlerTable
    {
        static constexpr size_t kCount = static_cast<size_t>( ReflectBuiltinIndex::kCount );
        static_assert( kCount <= 0xFF, "칸 번호가 uint8 에 든다" );

        // 내장형마다 처리기 넷을 모두 두지 않는다. 오브젝트 읽기 · 쓰기 문맥(`makeGameObjectContext`)은 오브젝트마다 서고 핸들 처리기 둘만 덮는데,
        // 표가 내장형 수 × 넷의 처리기 배열이면 오브젝트마다 처리기 184 개(약 9 KB)를 만들고 지웠다. 찾기는 여전히 색인 한 번이다.
        array<optional<uint8>, kCount> _arrSlotIndex{}; ///< 내장형 색인 → `_listSlot` 칸(없으면 이 문맥에 처리기가 없다)
        vector<HandlerSlot>            _listSlot{};

        /** @brief 내장형 @p builtinIndex 의 칸입니다. 없으면 빈 칸을 더한다. */
        HandlerSlot& getOrCreateSlot( const ReflectBuiltinIndex builtinIndex )
        {
            optional<uint8>& slotIndex = _arrSlotIndex[static_cast<size_t>( builtinIndex )];
            if ( slotIndex.has_value() == false )
            {
                slotIndex = static_cast<uint8>( _listSlot.size() );
                _listSlot.push_back( HandlerSlot{} );
            }
            return _listSlot[*slotIndex];
        }

        /** @brief 정규 이름 그대로인 내장형 자리입니다. 별칭은 받지 않는다 — 처리기는 정규 이름으로 등록하고, 등록이 레지스트리를 묻지 않게(기본 문맥은 엔진보다 먼저 만들 수 있다). */
        static ReflectBuiltinIndex findExactIndex( const hashed_string& typeName )
        {
            for ( size_t index = 0; index < kCount; ++index )
            {
                if ( ReflectBuiltinInfo::getBuiltinTypeName( static_cast<ReflectBuiltinIndex>( index ) ) == typeName )
                    return static_cast<ReflectBuiltinIndex>( index );
            }
            return ReflectBuiltinIndex::kNone;
        }

        /** @brief 내장형 자리 @p builtinIndex 의 처리기를 자기 표 먼저, 없으면 빌려 온 표에서 찾습니다. */
        template <typename TFn>
        static const TFn* findByIndex( const SerializeContext* pContext, const ReflectBuiltinIndex builtinIndex, TFn HandlerSlot::* pHandler )
        {
            if ( builtinIndex >= ReflectBuiltinIndex::kCount )
                return nullptr;
            for ( ; pContext != nullptr; pContext = pContext->_pHandlerFallback )
            {
                const BuiltinHandlerTable* const pTable = pContext->_pBuiltinHandlers.get();
                if ( pTable == nullptr )
                    continue;
                const optional<uint8> slotIndex = pTable->_arrSlotIndex[static_cast<size_t>( builtinIndex )];
                if ( slotIndex.has_value() == false )
                    continue;
                const TFn& handler = pTable->_listSlot[*slotIndex].*pHandler;
                if ( handler.isBound() )
                    return &handler;
            }
            return nullptr;
        }

        /** @brief 이름 @p typeName 의 처리기를 찾습니다. 내장형 이름은 색인 표를, 그 밖은 이름 맵을 자기 것 먼저 본다. */
        template <typename TFn>
        static const TFn* findByName( const SerializeContext* pContext, const hashed_string& typeName, TFn HandlerSlot::* pHandler )
        {
            const ReflectBuiltinIndex builtinIndex = findExactIndex( typeName );
            if ( builtinIndex != ReflectBuiltinIndex::kNone )
                return findByIndex( pContext, builtinIndex, pHandler );
            for ( ; pContext != nullptr; pContext = pContext->_pHandlerFallback )
            {
                const auto it = pContext->_mapHandler.find( typeName );
                if ( it == pContext->_mapHandler.end() )
                    continue;
                const TFn& handler = it->second.*pHandler;
                if ( handler.isBound() ) // 칸 넷을 함께 들므로 바이너리만 등록한 이름의 글 칸은 비어 있다
                    return &handler;
            }
            return nullptr;
        }
    };

    SerializeContext::HandlerSlot& SerializeContext::editHandlerSlot( const hashed_string& typeName )
    {
        // 내장형은 색인 표에만, 그 밖은 이름 맵에만 둔다(이름 조회가 내장형 이름을 색인으로 바꾼다).
        const ReflectBuiltinIndex builtinIndex = BuiltinHandlerTable::findExactIndex( typeName );
        if ( builtinIndex == ReflectBuiltinIndex::kNone )
            return _mapHandler[typeName];
        if ( _pBuiltinHandlers == nullptr )
            _pBuiltinHandlers = make_shared<BuiltinHandlerTable>();
        else if ( _pBuiltinHandlers.use_count() > 1 )
            _pBuiltinHandlers = make_shared<BuiltinHandlerTable>( *_pBuiltinHandlers ); // 사본과 나누던 표는 떼어 내고 쓴다
        return _pBuiltinHandlers->getOrCreateSlot( builtinIndex );
    }

    void SerializeContext::registerBinaryHandler( const hashed_string& typeName, BinaryWriteFunction writeFn, BinaryReadFunction readFn )
    {
        HandlerSlot& slot  = editHandlerSlot( typeName );
        slot._binaryWriter = std::move( writeFn );
        slot._binaryReader = std::move( readFn );
    }

    void SerializeContext::registerTextHandler( const hashed_string& typeName, TextWriteFunction writeFn, TextReadFunction readFn, TextEqualFunction equalFn )
    {
        HandlerSlot& slot       = editHandlerSlot( typeName );
        slot._textWriter._write = std::move( writeFn );
        slot._textWriter._equal = std::move( equalFn );
        slot._textReader        = std::move( readFn );
    }

    const SerializeContext::BinaryWriteFunction* SerializeContext::findBinaryWriter( const ReflectBuiltinIndex builtinIndex ) const
    {
        return BuiltinHandlerTable::findByIndex( this, builtinIndex, &HandlerSlot::_binaryWriter );
    }

    const SerializeContext::BinaryReadFunction* SerializeContext::findBinaryReader( const ReflectBuiltinIndex builtinIndex ) const
    {
        return BuiltinHandlerTable::findByIndex( this, builtinIndex, &HandlerSlot::_binaryReader );
    }

    const SerializeContext::TextWriteFunction* SerializeContext::findTextWriter( const ReflectBuiltinIndex builtinIndex ) const
    {
        const TextWriter* const pWriter = BuiltinHandlerTable::findByIndex( this, builtinIndex, &HandlerSlot::_textWriter );
        return pWriter != nullptr ? &pWriter->_write : nullptr;
    }

    const SerializeContext::TextReadFunction* SerializeContext::findTextReader( const ReflectBuiltinIndex builtinIndex ) const
    {
        return BuiltinHandlerTable::findByIndex( this, builtinIndex, &HandlerSlot::_textReader );
    }

    const SerializeContext::BinaryWriteFunction* SerializeContext::findBinaryWriter( const hashed_string& typeName ) const
    {
        return BuiltinHandlerTable::findByName( this, typeName, &HandlerSlot::_binaryWriter );
    }

    const SerializeContext::BinaryReadFunction* SerializeContext::findBinaryReader( const hashed_string& typeName ) const
    {
        return BuiltinHandlerTable::findByName( this, typeName, &HandlerSlot::_binaryReader );
    }

    const SerializeContext::TextWriteFunction* SerializeContext::findTextWriter( const hashed_string& typeName ) const
    {
        const TextWriter* const pWriter = BuiltinHandlerTable::findByName( this, typeName, &HandlerSlot::_textWriter );
        return pWriter != nullptr ? &pWriter->_write : nullptr;
    }

    const SerializeContext::TextEqualFunction* SerializeContext::findTextEqual( const hashed_string& typeName ) const
    {
        const TextWriter* const pWriter = BuiltinHandlerTable::findByName( this, typeName, &HandlerSlot::_textWriter );
        return pWriter != nullptr && pWriter->_equal.isBound() ? &pWriter->_equal : nullptr;
    }

    const SerializeContext::TextReadFunction* SerializeContext::findTextReader( const hashed_string& typeName ) const
    {
        return BuiltinHandlerTable::findByName( this, typeName, &HandlerSlot::_textReader );
    }

    const TypeRegistry& SerializeContext::getTypeRegistry() const
    {
        return engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    }

    void* SerializeContext::createOwnedPointer( string_view writtenName, const TypeInfo*& pOutType ) const
    {
        pOutType                       = nullptr;
        const hashed_string typeName   = hashed_string::findInterned( writtenName );
        const TypeInfo*     pType      = typeName.empty() ? nullptr : getTypeRegistry().findType( typeName );
        const bool          bCreatable = pType != nullptr && _pOwnedPointerCreateFn != nullptr;
        void* const         pObject    = bCreatable ? _pOwnedPointerCreateFn( _pOuterInstance, typeName ) : nullptr;
        if ( pObject != nullptr )
            pOutType = pType;
        return pObject;
    }

    SerializeContext SerializeContext::deriveFromDefault( SerializePurpose purpose )
    {
        // 기본 문맥은 설정 없이 표만 빌리므로 빌린 문맥도 같은 꼴이다. 기본 문맥을 거치지 않고 표를 바로 가리킨다.
        SerializeContext derived{ purpose };
        derived._pHandlerFallback = &getBuiltinContext();
        return derived;
    }

    const SerializeContext& SerializeContext::getBuiltinContext()
    {
        static const SerializeContext s_builtinHandlers = []
        {
            // 처리기는 목적을 보지 않는다. 목적은 읽기 · 쓰기가 칸마다 본다(`PropertySerializer`).
            SerializeContext context{ SerializePurpose::Authoring };

#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, ... ) SerializeContextInternal::registerBuiltinBinary<CppType>( context, #CanonicalName );
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"

#undef SW_REFLECT_BUILTIN_TYPE

            using Internal = SerializeContextInternal;
            context.registerBinaryHandler( hashed_string( hashed_string::PredefinedNameType::NameType_string ), SW_DELEGATE_FUNCTION( BinaryWriteFunction, &Internal::writeStringBinary ),
                                           SW_DELEGATE_FUNCTION( BinaryReadFunction, &Internal::readStringBinary ) );
            context.registerBinaryHandler( hashed_string( hashed_string::PredefinedNameType::NameType_hashed_string ), SW_DELEGATE_FUNCTION( BinaryWriteFunction, &Internal::writeHashedStringBinary ),
                                           SW_DELEGATE_FUNCTION( BinaryReadFunction, &Internal::readHashedStringBinary ) );
            context.registerBinaryHandler( hashed_string( hashed_string::PredefinedNameType::NameType_atomic_bool ), SW_DELEGATE_FUNCTION( BinaryWriteFunction, &Internal::writeAtomicBoolBinary ),
                                           SW_DELEGATE_FUNCTION( BinaryReadFunction, &Internal::readAtomicBoolBinary ) );

#define SW_BUILTIN_TEXT_none( CanonicalName, CppType )
#define SW_BUILTIN_TEXT_num( CanonicalName, CppType )    SerializeContextInternal::registerNumericTextHandler<CppType>( context, hashed_string( hashed_string::PredefinedNameType::NameType_##CanonicalName ) );
#define SW_BUILTIN_TEXT_packed( CanonicalName, CppType ) SerializeContextInternal::registerPackedTextHandler<CppType>( context, #CanonicalName );

#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, ... ) SW_BUILTIN_TEXT_##TextConv( CanonicalName, CppType )
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"

#undef SW_REFLECT_BUILTIN_TYPE
#undef SW_BUILTIN_TEXT_none
#undef SW_BUILTIN_TEXT_num
#undef SW_BUILTIN_TEXT_packed

            context.registerTextHandler( hashed_string( hashed_string::PredefinedNameType::NameType_bool ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeBoolText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readBoolText ) );
            context.registerTextHandler( hashed_string( hashed_string::PredefinedNameType::NameType_atomic_bool ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeAtomicBoolText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readAtomicBoolText ) );
            Internal::registerDeclaredNameHandlers<TagID>( context, hashed_string( hashed_string::PredefinedNameType::NameType_TagID ) );
            Internal::registerDeclaredNameHandlers<FlagName>( context, hashed_string( FlagName::kTypeName ) );
            Internal::registerDeclaredNameHandlers<AttributeName>( context, hashed_string( AttributeName::kTypeName ) );
            context.registerTextHandler( hashed_string( hashed_string::PredefinedNameType::NameType_string ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeStringText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readStringText ) );
            context.registerTextHandler( hashed_string( hashed_string::PredefinedNameType::NameType_hashed_string ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeHashedStringText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readHashedStringText ) );
            context.registerTextHandler( hashed_string( "SlotHandle" ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeSlotHandleText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readSlotHandleText ) );
            context.registerTextHandler( hashed_string( "Duration" ), SW_DELEGATE_FUNCTION( TextWriteFunction, &Internal::writeDurationText ),
                                         SW_DELEGATE_FUNCTION( TextReadFunction, &Internal::readDurationText ) );
            Internal::registerTimePointTextHandler<UnixMilliseconds>( context, ReflectBuiltinOf<UnixMilliseconds>::kIndex );
            Internal::registerTimePointTextHandler<MonotonicMilliseconds>( context, ReflectBuiltinOf<MonotonicMilliseconds>::kIndex );
            Internal::registerTimePointTextHandler<MonotonicNanoseconds>( context, ReflectBuiltinOf<MonotonicNanoseconds>::kIndex );

            context.registerTextValue<DataPath>();
            context.registerTextValue<AssetTagName>();
            context.registerTextValue<AssetRefBase>();
            context.registerTextValue<CatalogKeyBase>();
            context.registerTextValue<RawJSONText>();
            Secret32::registerSerializeHandler( context );
            SecretText::registerSerializeHandler( context );
            SecretBytes::registerSerializeHandler( context );
            SerializeContextInternal::registerHandleTextHandlers( context );

            SerializeContextInternal::registerFloatVectorTextHandlers( context );
            ReflectedAny::registerHandlers( context );
            return context;
        }();
        return s_builtinHandlers;
    }

    const SerializeContext& SerializeContext::getDefault( SerializePurpose purpose )
    {
        // 목적마다 문맥 하나이고 처리기 표는 모두 `getBuiltinContext` 한 벌을 빌린다.
        static const vector<SerializeContext> s_listContext = []
        {
            vector<SerializeContext> listContext;
            listContext.reserve( kEnumCount<SerializePurpose> );
            for ( const SerializePurpose each : EnumRange<SerializePurpose>{} )
            {
                listContext.push_back( deriveFromDefault( each ) );
            }
            return listContext;
        }();
        return s_listContext[static_cast<size_t>( purpose )];
    }

} // namespace sw
