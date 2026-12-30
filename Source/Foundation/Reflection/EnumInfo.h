/**
 * @file EnumInfo.h
 * @brief 열거형 하나의 리플렉션 정보입니다.
 */
#pragma once

#include "Core/ReflectionSchema/ReflectionConstants.h"

#include "Foundation/Reflection/ReflectMetadataBox.h"

namespace sw
{
    struct EnumEditorMetadata;
    struct EnumInfoDesc;
    struct EnumeratorEditorMetadata;

    /// @brief 등록된 enum 의 정보입니다. 이름과 값의 대응, Flags 여부, Invalid 와 Count 센티널을 담습니다.
    struct SW_API EnumInfo
    {
        /** @brief 열거자 하나(이름 · 값 · 고정 글)입니다. `EnumInfo::_listEnumerator` 의 원소입니다. */
        struct EnumeratorInfo
        {
            hashed_string _name;
            int64         _value{ 0 };
            /**
             * @brief 열거자 이름과 철자가 다른 고정 글(`ENUMERATOR( Text = "viewer" )`)입니다. 적지 않은 열거형은 비어 있습니다.
             * @details 이름처럼 intern 하지 않고 값으로 든다. `hashed_string` 은 대소문자를 가리지 않아 `"viewer"` 가 먼저 올라온 `"Viewer"` 의 철자로 읽힌다.
             */
            string _text{};
        };

        static constexpr int32 kFlagTextReserve = 64;

        unordered_map<hashed_string, int64> _mapNameToValue; ///< 지금 열거자 이름만 담습니다. 옛 이름은 `_mapRedirectNameToValue` 에 있습니다
        unordered_map<int64, hashed_string> _mapValueToName;
        /**
         * @brief 옛 열거자 이름에서 지금 값으로 가는 리다이렉트 표입니다. 이름을 바꾸거나 지운 열거자(`ENUM( ValueAlias = "Old:Current" )`)를 생성기가 채웁니다.
         * @details 텍스트 이름 읽기는 지금 이름에서 찾지 못했을 때만 이 표를 봅니다(바이너리 이름 해시는 `_mapNameHashToValue`). 쓰기는 이 이름을 쓰지 않습니다.
         *          선언이 없는 옛 이름은 여기 없으므로 읽기가 실패합니다(조용히 기본값으로 읽지 않습니다).
         */
        unordered_map<hashed_string, int64> _mapRedirectNameToValue;
        /** @brief 위 두 이름 표를 이름 해시로 여는 표입니다(바이너리 읽기). `createFromDesc` 가 지금 이름을 먼저 넣어 같은 해시의 옛 이름을 이깁니다. */
        unordered_map<uint32, int64> _mapNameHashToValue;
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h` — 커스텀 메타)입니다. 열거형을 등록할 때 `TypeRegistry` 가 붙이고, 없으면(배포 · 적은 것 없음) nullptr 입니다. */
        const EnumEditorMetadata* _pEditor;
        /** @brief 열거자마다 드는 값(`ENUMERATOR( Data = … )`)의 배열입니다(열거자 값으로 색인, `EnumDataDesc`). 그 모듈의 상수라 모듈을 내리면 `TypeRegistry` 가 비운다. 없으면 nullptr 입니다. */
        const void*   _pData;
        uint64        _dataTypeKey; ///< `_pData` 원소 형식의 키(`Hash::computeTypeKey`)
        hashed_string _name;
        hashed_string _fullyQualifiedName;
        hashed_string _moduleName;
        /**
         * @brief 값이 곧 인덱스인 이름 목록입니다. 열거자 값이 `0..N-1` 로 빈틈없는 열거형에만 생성기가 채우고, 그 밖에는 비어 있습니다.
         * @details `getCStringByValue` 이 해시 맵 대신 이 목록을 봅니다. 원소는 `_mapValueToName` 과 같은 intern 된 이름이라 돌려주는 포인터도 같습니다.
         *          `EnumInfo` 가 값으로 가진다. 모듈의 정적 배열을 가리키면 핫 리로드 해제와 겹친 렌더 · 오디오 · 로거 스레드의 `EnumNameCache::getEnumName` 이
         *          해제된 저장소를 읽는다. intern 된 이름은 모듈보다 오래 살므로 묘비에도 그대로 둔다(`_mapValueToName` 과 같은 규칙).
         */
        vector<hashed_string> _listDenseName;
        /**
         * @brief 선언 순서의 열거자 목록입니다. `Count` 표식 열거자는 빠진다(에디터 선택지 · 반복은 이 목록을 돈다). 생성기가 채운 등록(`createFromDesc`)에만 있습니다.
         * @details 이름 표(`_mapNameToValue`)에는 표식 열거자도 남는다 — 필드에 든 표식 값을 이름으로 쓰고 읽는 왕복(`tryParseText`)이 그 이름을 본다.
         */
        vector<EnumeratorInfo> _listEnumerator;
        int64                  _invalidValue{ 0 };
        int64                  _countValue{ 0 };
        uint8                  _size{ sizeof( int32 ) };
        uint8                  _bIsBitFlag    : 1;
        uint8                  _bHasInvalid   : 1;
        uint8                  _bHasCount     : 1;
        uint8                  _bIsSigned     : 1; ///< 기반 타입이 부호 있는 정수인지 나타낸다. 좁은 값을 메모리에서 읽을 때의 확장 방식이 이것으로 정해진다
        [[maybe_unused]] uint8 _reservedFlags : 4;

        /** @brief 비어 있는 이름-값 맵으로 만듭니다. */
        EnumInfo() noexcept;

        /**
         * @brief 항목 표에서 이름 표 · 값 표 · 리다이렉트 표 · 열거자 목록 · 인덱스 목록을 짓습니다.
         * @details 같은 값의 이름이 여럿이면 값 → 이름은 먼저 적은 열거자다. 표식(`Invalid` · `Count`)을 뺀 열거자 값이 `0..N-1` 로 빈틈없고 겹치지 않으면
         *          값이 곧 인덱스인 이름 목록(`_listDenseName`)을 채운다(비트 플래그 제외). 표식 이름이 표에 없으면 멈춘다 — 생성기가 이미 확인한다.
         */
        [[nodiscard]] static EnumInfo createFromDesc( const EnumInfoDesc& desc );

        /** @brief 열거자 @p name 의 표시 메타(`ENUMERATOR( … )`)입니다. 적지 않았거나 에디터 메타데이터가 없으면(배포) 기본값입니다. */
        const EnumeratorEditorMetadata& findEnumeratorEditorMetadata( const hashed_string& name ) const noexcept;

        /**
         * @brief 메모리 포인터에서 실제 enum 크기만큼 안전하게 읽어 int64 로 반환합니다.
         * @details 기반 타입의 부호에 따라 확장한다. 이름 맵(`_mapValueToName`)의 값도 같은 규칙으로 만든다(생성 코드의 `static_cast<int64>( 열거자 )`).
         *          둘이 어긋나면 `uint8` 의 0x80 이나 `int8` 의 -1 같은 값이 이름을 잃는다.
         */
        int64 readValueFromMemory( const void* pPointer ) const noexcept
        {
            if ( pPointer == nullptr )
                return 0;
            const bool bSigned = _bIsSigned != SW_FALSE;
            switch ( _size )
            {
                case 1:
                    return bSigned ? static_cast<int64>( *static_cast<const int8*>( pPointer ) ) : static_cast<int64>( *static_cast<const uint8*>( pPointer ) );
                case 2:
                    return bSigned ? static_cast<int64>( *static_cast<const int16*>( pPointer ) ) : static_cast<int64>( *static_cast<const uint16*>( pPointer ) );
                case 8:
                    return *static_cast<const int64*>( pPointer );
                case 4:
                default:
                    return bSigned ? static_cast<int64>( *static_cast<const int32*>( pPointer ) ) : static_cast<int64>( *static_cast<const uint32*>( pPointer ) );
            }
        }

        /** @brief int64 값을 실제 enum 크기만큼만 메모리에 안전하게 씁니다. */
        void writeValueToMemory( void* pPointer, int64 rawValue ) const noexcept
        {
            if ( pPointer == nullptr )
                return;
            switch ( _size )
            {
                case 1:
                {
                    *static_cast<uint8*>( pPointer ) = static_cast<uint8>( rawValue );
                    break;
                }
                case 2:
                {
                    *static_cast<uint16*>( pPointer ) = static_cast<uint16>( rawValue );
                    break;
                }
                case 8:
                {
                    *static_cast<int64*>( pPointer ) = rawValue;
                    break;
                }
                case 4:
                default:
                {
                    *static_cast<int32*>( pPointer ) = static_cast<int32>( rawValue );
                    break;
                }
            }
        }

        /** @brief ENUM(Invalid, Count) 센티널을 반영해 유효한 값인지 판단합니다. 메타가 없으면 true 입니다. */
        bool isValidValue( int64 value ) const noexcept
        {
            if ( _bHasInvalid != SW_FALSE && value == _invalidValue )
                return false;
            return isEndMarker( value ) == false;
        }

        /** @brief @p value 가 끝 표식(`Count`)이거나 그 뒤인지입니다. 표식이 없는 열거형은 늘 false 입니다. 끝 표식은 열거 크기 표의 칸 수라 글 읽기(`tryParse` · `tryParseText`)와 바이너리 읽기(`ValueSerializer`)가 값으로 받지 않습니다. */
        [[nodiscard]] bool isEndMarker( int64 value ) const noexcept
        {
            return _bHasCount != SW_FALSE && value >= _countValue;
        }

        /**
         * @brief @p value 가 선언된 열거자인지(비트 플래그면 선언된 비트들의 조합인지) 판단합니다. 표식(`Invalid` · `Count`)은 거절합니다.
         * @details 남이 보낸 바이트를 읽는 쪽(`StateIO::reflected`)이 쓴다 — `isValidValue` 는 표식만 보므로 열거자 밖 값(`Boss` 다음의 9)이 그대로 들어왔다.
         */
        [[nodiscard]] bool isDeclaredValue( int64 value ) const noexcept
        {
            if ( isValidValue( value ) == false )
                return false;
            if ( _bIsBitFlag == SW_FALSE )
                return ContainerUtil::contains( _mapValueToName, value );
            return ( value & ~collectDeclaredBits() ) == 0;
        }

        /** @brief 값의 이름입니다(해시 · 맵 키용, 언리얼 `UEnum::GetNameByValue`). 열거자 `None` 은 빈 이름이다 — 글로 쓸 때는 `toString` 을 쓴다. */
        hashed_string getNameByValue( int64 rawValue ) const
        {
            auto iter = _mapValueToName.find( rawValue );
            return iter != _mapValueToName.end() ? iter->second : hashed_string();
        }

        /** @brief 값의 표시 글입니다(언리얼 `UEnum::GetNameStringByValue`) — 열거자 `None` 도 "None" 이다. 모르는 값은 빈 글이다. 글은 이름 표의 영구 글이다. */
        string_view toString( int64 rawValue ) const
        {
            const auto iter = _mapValueToName.find( rawValue );
            return iter != _mapValueToName.end() ? iter->second.toString() : string_view{}; // 모르는 값을 "None"(0 으로 읽힌다)으로 적지 않는다
        }

        /** @brief 비트플래그 값의 표시 글(`A | B`, 0 은 `None`)입니다. 텍스트 직렬화가 적는 글과 같다. */
        string_view getFlagsStringByValue( int64 rawValue ) const
        {
            if ( _bIsBitFlag == SW_FALSE )
                return toString( rawValue );
            const hashed_string name = getFlagsNameByValue( rawValue );
            return ( name.empty() && rawValue != 0 ) ? string_view{} : name.toString(); // 이름이 덮지 못한 값은 빈 글이다(0 만 None)
        }

        /**
         * @brief 비트플래그 값에서 켜진 열거자의 이름을 모으고, 이름이 덮지 못한 비트를 반환합니다.
         * @details 단일 비트 열거자의 이름만 쓴다 — 조합 열거자(`All = A | B`)는 `A | B` 로 풀어 적는다(magic_enum 플래그 글과 같은 규칙). 조합 이름을 겹쳐 적으면
         *          같은 값이 `A | B | All` 처럼 길어지고, 조합을 바꾸면 옛 글의 뜻이 바뀐다. 단일 비트 이름이 없는 비트만 그 비트를 덮는 조합 이름으로 적는다(값을 잃지 않는다).
         *          `_mapValueToName` 만 쓰고 ValueAlias 는 겹쳐 적지 않는다. 텍스트(`getFlagsStringByValue`)와 바이너리(`ValueSerializer` 의 열거자 식별 인코딩)가
         *          같은 이름을 적도록 이 규칙을 한 곳에 둔다. 읽기(`tryParseFlags`)는 `A | B` 의 토큰마다 이름을 받는다 — 조합 이름(`All`)도 받는다(손으로 쓴 데이터).
         */
        int64 collectFlagNames( int64 value, vector<hashed_string>& outListName ) const
        {
            outListName.clear();
            int64 coveredBits{ 0 };
            for ( const auto& [bitValue, name] : _mapValueToName )
            {
                if ( isSingleBit( bitValue ) && ( value & bitValue ) == bitValue )
                {
                    outListName.push_back( name );
                    coveredBits |= bitValue;
                }
            }
            for ( const auto& [bitValue, name] : _mapValueToName )
            {
                const int64 uncoveredBits = value & ~coveredBits;
                if ( uncoveredBits == 0 )
                    break;
                const bool bComposite     = bitValue != 0 && isSingleBit( bitValue ) == false;
                const bool bCoversNewBits = ( value & bitValue ) == bitValue && ( bitValue & uncoveredBits ) != 0;
                if ( bComposite && bCoversNewBits )
                {
                    outListName.push_back( name );
                    coveredBits |= bitValue;
                }
            }
            return value & ~coveredBits;
        }

        /**
         * @brief 이름 해시로 열거자 값을 찾습니다. 지금 이름의 해시가 옛 이름(리다이렉트)의 해시보다 먼저입니다.
         * @details 바이너리는 열거자를 이 해시로 저장한다. 값이 아니라 이름이 열거자의 정체성이기 때문이다.
         *          표식 값(`Invalid` · `Count`)도 표에 있는 대로 돌려준다. 끝 표식 거절은 읽는 쪽(`ValueSerializer` 의 열거 바이너리 읽기)이 한다.
         *          읽기 실패 되돌리기는 끝 표식도 돌려놓아야 해서, 거절은 읽기 문맥을 아는 쪽에 둔다.
         *          이름 해시는 대소문자를 구분하지 않는다(`hashed_string` 이 그렇다). 바이너리는 엔진이 쓴 해시라 철자가 갈릴 일이 없고, 텍스트 읽기는 철자 그대로 견준다.
         *          옛 이름(`ValueAlias` · `Removed`)은 실제 게임 데이터가 생긴 뒤 이름을 바꾸거나 지울 때 쓰는 수단이고, 그 전에는 데이터를 새 이름으로 다시 쓴다.
         */
        [[nodiscard]] bool tryGetValueByNameHash( uint32 nameHash, int64& outValue ) const
        {
            const auto foundIt = _mapNameHashToValue.find( nameHash );
            if ( foundIt == _mapNameHashToValue.end() )
                return false;
            outValue = foundIt->second;
            return true;
        }

        /** @brief 값에 해당하는 열거자 이름 글입니다(열거자 `None` 은 "None"). Invalid 나 Count 센티널이거나 이름이 없으면 nullptr 입니다. */
        const utf8* getCStringByValue( int64 value ) const
        {
            if ( isValidValue( value ) == false )
                return nullptr;
            if ( _listDenseName.empty() == false )
            {
                const bool bInRange = 0 <= value && value < static_cast<int64>( _listDenseName.size() );
                return bInRange ? _listDenseName[static_cast<size_t>( value )].toString().data() : nullptr;
            }
            // 열거자 `None` 의 이름은 빈 이름이라 표시 글(`toString`)로 꺼낸다. 그 `data()` 는 널로 끝나는 영구 글이다.
            if ( _bIsBitFlag != SW_FALSE )
            {
                const hashed_string name = getFlagsNameByValue( value );
                return ( name.empty() && value != 0 ) ? nullptr : name.toString().data();
            }
            const auto iter = _mapValueToName.find( value );
            return iter != _mapValueToName.end() ? iter->second.toString().data() : nullptr;
        }

        /**
         * @brief 값 @p value 의 고정 글(`ENUMERATOR( Text = … )`)입니다. 글을 적지 않은 열거형이거나 선언된 열거자가 아니면 nullptr 입니다.
         * @details 글은 이 `EnumInfo` 가 든다 — 그 열거형의 모듈을 다시 올리기 전까지 유효하다(오래 들 값은 복사한다). 열거자가 수십 개라 목록을 그대로 훑는다.
         */
        [[nodiscard]] const utf8* findTextByValue( int64 value ) const noexcept
        {
            for ( const EnumeratorInfo& enumerator : _listEnumerator )
            {
                if ( enumerator._value == value )
                    return enumerator._text.empty() ? nullptr : enumerator._text.c_str();
            }
            return nullptr;
        }

        /** @brief 고정 글 @p text(철자 그대로)의 열거자 값을 @p outValue 에 씁니다. 그런 글이 없으면 false 이고 @p outValue 는 그대로입니다. 열거자 이름은 받지 않는다(`tryParse`). */
        [[nodiscard]] bool tryParseDeclaredText( string_view text, int64& outValue ) const noexcept
        {
            for ( const EnumeratorInfo& enumerator : _listEnumerator )
            {
                if ( enumerator._text.empty() == false && string_view( enumerator._text ) == text )
                {
                    outValue = enumerator._value;
                    return true;
                }
            }
            return false;
        }

        /** @brief 이름을 값으로 바꿉니다. 철자는 열거자 이름 그대로여야 하고(대소문자가 다르면 모르는 이름), 비트플래그는 `A|B` 도 허용합니다. */
        [[nodiscard]] bool tryParse( string_view name, int64& outValue ) const
        {
            if ( name.empty() )
                return false;

            int64 namedValue{ 0 };
            if ( tryGetValueByText( name, namedValue ) )
            {
                if ( isValidValue( namedValue ) == false )
                    return false;
                outValue = namedValue;
                return true;
            }

            int64      flagsValue{ 0 };
            const bool bInvalidFlagsText = _bIsBitFlag == SW_FALSE || tryParseFlags( name, flagsValue ) == false || isValidValue( flagsValue ) == false;
            if ( bInvalidFlagsText )
                return false;
            outValue = flagsValue;
            return true;
        }

        /**
         * @brief 에셋이나 설정 텍스트를 값으로 읽습니다. 이름(철자 그대로), 비트플래그의 `A | B`, 알려진 값의 숫자를 받습니다.
         * @details 모르는 이름이나 모르는 플래그 토큰이 하나라도 있으면 false 다. 아는 토큰만 남기거나 0 으로 읽지 않는다.
         *          에셋과 설정 텍스트를 값으로 읽는 경로는 이 함수 하나다(직렬화기, 머티리얼).
         *
         *          `tryParse` 와 달리 `Invalid` 표식은 받는다. 직렬화는 필드에 들어 있는 값을 이름으로 적으므로(`Key::Unknown` 은 "바인딩 없음"이다)
         *          읽기도 그 이름을 받아야 왕복이 맞는다. 끝 표식(`Count`)은 이름이든 숫자든 받지 않는다. 값이 아니라 칸 수라서, 받으면 데이터의
         *          한 낱말이 열거 크기 표(`EnumArray` · 손 배열)를 한 줄 넘겨 읽는다(언리얼도 `_MAX` 를 숨긴 열거자로 두어 저작 값으로 받지 않는다).
         *          실패하면 @p outValue 는 그대로다. 이름을 해시로 바꾸지 않는다. 에셋 텍스트를 전역 이름 테이블에 넣지 않기 위해서다.
         */
        [[nodiscard]] bool tryParseText( string_view text, int64& outValue ) const
        {
            const string_view trimmed = StringUtil::trim( text );
            // 비트플래그의 빈 텍스트는 "아무 비트도 없음"이다(손으로 쓴 에셋). 쓰는 쪽은 0 을 `None` 으로 적는다(`getFlagsStringByValue`).
            if ( trimmed.empty() && _bIsBitFlag != SW_FALSE )
            {
                outValue = 0;
                return true;
            }
            int64      parsed{ 0 };
            const bool bNamed = tryGetValueByText( trimmed, parsed ) || ( _bIsBitFlag != SW_FALSE && tryParseFlags( trimmed, parsed ) );
            if ( bNamed == false )
            {
                if ( StringUtil::parseInt64( trimmed, parsed ) == false )
                    return false;
                const bool bDeclared = _bIsBitFlag != SW_FALSE ? ( parsed & ~collectDeclaredBits() ) == 0 : ContainerUtil::contains( _mapValueToName, parsed );
                if ( bDeclared == false )
                    return false;
            }
            if ( isEndMarker( parsed ) )
                return false;
            outValue = parsed;
            return true;
        }

        /**
         * @brief 읽지 못한 글 @p text 와 대소문자만 다른 열거자 이름입니다(읽기 오류의 제안 글). 없으면 빈 글입니다. `A | B` 는 토큰마다 보지 않고 글 전체를 견줍니다.
         * @details 읽기는 철자 그대로라 `render` 는 `Render` 가 아니다(대소문자 무시는 같은 값을 여러 철자로 데이터에 쌓는다). 그 대신 오류 글이 고칠 철자를 말한다.
         */
        [[nodiscard]] string_view findCaseVariantName( string_view text ) const
        {
            const string_view trimmed = StringUtil::trim( text );
            for ( const auto& [nameKey, enumValue] : _mapNameToValue )
            {
                // 끝 표식은 읽히지 않는 이름이라 제안하지 않는다(`count` 에 `Count` 를 권하면 또 거절된다).
                if ( isEndMarker( enumValue ) == false && StringUtil::equals( trimmed, nameKey.toString(), TextCase::IgnoreCase ) )
                    return nameKey.toString();
            }
            return {};
        }

    private:
        /** @brief 선언된 열거자 값을 모두 OR 한 비트입니다(비트플래그의 선언 비트 집합). */
        int64 collectDeclaredBits() const noexcept
        {
            int64 declaredBits = 0;
            for ( const auto& [bitValue, name] : _mapValueToName )
            {
                declaredBits |= bitValue;
            }
            return declaredBits;
        }

        /** @brief 비트가 정확히 하나 켜진 값인지 봅니다. */
        static constexpr bool isSingleBit( int64 value ) noexcept
        {
            const uint64 bits = static_cast<uint64>( value );
            return bits != 0 && ( bits & ( bits - 1 ) ) == 0;
        }

        /**
         * @brief 이름 → 값 표 하나에서 글(철자 그대로)로 찾습니다. 글을 intern 하지 않습니다.
         * @details 열거자 이름은 등록할 때 intern 됐으므로 찾기만 해도 같은 키가 나오고, 에셋의 모르는 글은 전역 이름 표에 들어가지 않는다.
         *          `hashed_string` 같음은 대소문자를 무시하므로 찾은 키의 철자를 한 번 더 견준다(대소문자 무시는 이름마다 별칭을 만든다).
         */
        [[nodiscard]] static bool tryGetValueInMapByText( const unordered_map<hashed_string, int64>& mapNameToValue, string_view text, int64& outValue )
        {
            const auto foundIt = mapNameToValue.find( hashed_string::findInterned( text ) );
            if ( foundIt == mapNameToValue.end() || foundIt->first.toString() != text )
                return false;
            outValue = foundIt->second;
            return true;
        }

        /**
         * @brief 열거자 이름 글(철자 그대로)로 값을 찾습니다. 지금 이름에 없을 때만 리다이렉트 표를 봅니다.
         * @details 텍스트 읽기(`tryParse` · `tryParseText` · `tryParseFlags`)가 모두 이 함수를 써서 바이너리(`tryGetValueByNameHash`)와 같은 옛 이름을 받습니다.
         */
        [[nodiscard]] bool tryGetValueByText( string_view text, int64& outValue ) const
        {
            if ( tryGetValueInMapByText( _mapNameToValue, text, outValue ) )
                return true;
            return tryGetValueInMapByText( _mapRedirectNameToValue, text, outValue );
        }

        /** @brief `A | B` 를 읽습니다. 토큰마다 알려진 이름(철자 그대로)이어야 하며, 하나라도 모르면 false 입니다. 표식 값 검사는 부르는 쪽이 합니다. */
        [[nodiscard]] bool tryParseFlags( string_view text, int64& outValue ) const
        {
            int64 result{ 0 };
            bool  bAnyToken = false;
            for ( const string_view token : StringUtil::split( text, "|", StringUtil::kSplitTrimDropEmpty ) )
            {
                int64      tokenValue{ 0 };
                const bool bKnown = tryGetValueByText( token, tokenValue );
                if ( bKnown )
                    result |= tokenValue;
                // `None` 은 0 열거자가 없는 플래그에 `getFlagsStringByValue` 가 0 을 적는 이름이다 . 읽을 때도 0 이어야 왕복이 맞는다.
                if ( bKnown == false && token != string_view{ constant::reflection::kNone } )
                    return false;
                bAnyToken = true;
            }
            if ( bAnyToken == false )
                return false;
            outValue = result;
            return true;
        }

        /** @brief 비트플래그 값의 이름(`A | B`)입니다. 비트플래그가 아니면 `getNameByValue` 와 같다. 글로 쓸 때는 `getFlagsStringByValue` 를 쓴다. */
        hashed_string getFlagsNameByValue( int64 rawValue ) const
        {
            if ( _bIsBitFlag == SW_FALSE )
                return getNameByValue( rawValue );

            if ( rawValue == 0 )
            {
                auto iter = _mapValueToName.find( 0 );
                return iter != _mapValueToName.end() ? iter->second : hashed_string( constant::reflection::kNone );
            }

            vector<hashed_string> listName;
            (void)collectFlagNames( rawValue, listName ); // 이름이 덮지 못한 비트는 텍스트에 적지 않는다
            string result;
            result.reserve( kFlagTextReserve );
            for ( const hashed_string& name : listName )
            {
                if ( result.empty() == false )
                    result += constant::reflection::kFlagSeparator;
                result += name.toString();
            }

            return hashed_string( result.c_str() );
        }
    };
} // namespace sw
