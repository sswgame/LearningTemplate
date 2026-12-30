#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <limits>

namespace sw
{
    namespace
    {
        struct GlobalVariableManagerInternal : private PassKeyAccess<GlobalValueStoreKey> // 칸에 바로 쓰는 열쇠는 관리자만 낸다(범위를 본 뒤 쓴다)
        {
            /** @brief 값 칸(`GlobalValueStorage<TBits>`, `GlobalVariableUtil::getData` 가 낸 주소)입니다. */
            template <typename TBits>
            static GlobalValueStorage<TBits>& getStorage( void* pData )
            {
                return *static_cast<GlobalValueStorage<TBits>*>( pData );
            }
            template <typename TBits>
            static const GlobalValueStorage<TBits>& getStorage( const void* pData )
            {
                return *static_cast<const GlobalValueStorage<TBits>*>( pData );
            }
            /** @brief 값 칸 @p pData 에 @p bits 를 씁니다. 범위는 부른 쪽이 먼저 본다. */
            template <typename TBits>
            static void storeBits( void* pData, TBits bits )
            {
                getStorage<TBits>( pData ).storeBits( makeKey(), bits );
            }

            /**
             * @brief enum 칸에 @p value 를 씁니다. 칸은 크기가 같은 정수 칸이다(`GlobalValueBits`, 1 · 2 바이트는 부호 없음). 칸에 담기지 않으면 쓰지 않고 false 입니다.
             * @details 자르면 257 이 1 로, 음수가 큰 수로 바뀌어 다른 열거자가 된다. 1 · 2 바이트 칸은 읽을 때 부호 없이 넓히므로 음수를 받지 않는다.
             */
            [[nodiscard]] static bool writeEnumValue( void* pData, uint32 typeSize, int64 value )
            {
                if ( pData == nullptr )
                    return false;
                switch ( typeSize )
                {
                    case 1:
                    {
                        if ( ( 0 <= value && value <= std::numeric_limits<uint8>::max() ) == false )
                            return false;
                        storeBits( pData, static_cast<uint8>( value ) );
                        return true;
                    }
                    case 2:
                    {
                        if ( ( 0 <= value && value <= std::numeric_limits<uint16>::max() ) == false )
                            return false;
                        storeBits( pData, static_cast<uint16>( value ) );
                        return true;
                    }
                    case 8:
                    {
                        storeBits( pData, value );
                        return true;
                    }
                    default:
                    {
                        if ( ( std::numeric_limits<int32>::min() <= value && value <= std::numeric_limits<int32>::max() ) == false )
                            return false;
                        storeBits( pData, static_cast<int32>( value ) );
                        return true;
                    }
                }
            }

            static int64 readEnumValue( const void* pData, uint32 typeSize )
            {
                if ( typeSize == 1 )
                    return getStorage<uint8>( pData ).loadBits();
                if ( typeSize == 2 )
                    return getStorage<uint16>( pData ).loadBits();
                if ( typeSize == 8 )
                    return getStorage<int64>( pData ).loadBits();
                return getStorage<int32>( pData ).loadBits();
            }

            /** @brief bool · int32 · float32 값을 글로 바꿉니다(enum 은 int32 숫자 글). 지금 값과 기본값이 같은 형식기를 쓴다. */
            template <typename T>
            static string formatScalar( T value )
            {
                if constexpr ( std::is_same_v<T, bool> )
                {
                    return value ? "true" : "false";
                }
                else
                {
                    // std::to_string 은 힙을 쓰므로 스택 버퍼로 바꾼다
                    StringBuilder<constant::buffer::kMax32> sb;
                    sb.append( value );
                    return sb.toString();
                }
            }

            /** @brief 기본값 칸의 형식이 변수와 맞지 않을 때의 비교입니다(두 쪽을 같은 글 형식으로 바꿔 견준다). 맞는 형식은 처리 표의 `_isAtDefault` 가 글 없이 견준다. */
            static bool isAtDefaultByText( const GlobalVariableInfo& info ) { return info.getValueAsString() == info.getDefaultValueAsString(); }

            /** @brief 디스크 경로 변수의 상대 경로 기준입니다(`setPathBaseFolder` - 기동 때 한 번, 그 뒤 읽기만). */
            static inline optional<AbsolutePath> s_pathBaseFolder;
        };

        /** @brief 잠금을 놓고 변수 정보 포인터를 쓰는 동안(방송) 수를 올려 둡니다. `unregisterVariablesByModule` 이 그동안 불리면 단언한다. */
        class ScopedGlobalVariableBroadcast
        {
        public:
            explicit ScopedGlobalVariableBroadcast( atomic<uint32>& broadcastCount )
                : _broadcastCount{ broadcastCount }
            {
                _broadcastCount.fetch_add( 1 );
            }
            ~ScopedGlobalVariableBroadcast() { _broadcastCount.fetch_sub( 1 ); }
            ScopedGlobalVariableBroadcast( const ScopedGlobalVariableBroadcast& )            = delete;
            ScopedGlobalVariableBroadcast& operator=( const ScopedGlobalVariableBroadcast& ) = delete;

        private:
            atomic<uint32>& _broadcastCount;
        };

        /**
         * @brief 타입 하나의 처리를 모은 처리 테이블의 행입니다. 모든 함수는 `_pData != nullptr` 인 변수만 받고, 변경 콜백은 부르지 않습니다(부르는 쪽이 부른다).
         * @details 게임 코드의 프레임 경로가 아니다(변수 값은 C++ 변수로 직접 읽는다). 명령줄 적용 · 프리셋 · 기본값 되돌리기와, 에디터 변수 줄이 보이는 줄마다 프레임마다 부르는 `isAtDefault` 가 거친다.
         */
        struct GlobalVariableTypeOps
        {
            /** @brief 타입 하나의 구현(함수들)과 이름(`kName`)입니다. */
            template <GlobalVariableType Type>
            struct Of;

            /** @brief 표시 · 프리셋용 타입 이름입니다(`GlobalVariableInfo::getTypeName`). */
            const utf8* _pName;
            /** @brief 현재 값을 문자열로 만듭니다. */
            string ( *_formatValue )( const GlobalVariableInfo& info );
            /** @brief 글을 파싱해 값을 씁니다. 읽지 못하면 값을 그대로 두고 false 입니다. */
            bool ( *_parseValue )( GlobalVariableInfo& info, string_view text );
            /** @brief 지금 값이 `_defaultValue` 와 같으면 true 입니다. 글을 짓지 않고 형식별로 견준다(에디터 변수 줄이 프레임마다 부른다). */
            bool ( *_isAtDefault )( const GlobalVariableInfo& info );
            /** @brief `_defaultValue` 를 값에 씁니다. 기본값의 타입이 다르면 아무것도 하지 않습니다. */
            void ( *_writeDefault )( GlobalVariableInfo& info );
            /** @brief 명령줄 인자(`-gv_*`)로 등록합니다. */
            void ( *_addCommandLineArgument )( CommandLine& commandLine, const GlobalVariableInfo& info );
            /**
             * @brief 명령줄 인자 값을 씁니다. 썼으면 true, 인자가 없거나 거절했으면 false 입니다.
             * @return 오류 쪽은 지금 읽을 수 없어 나중에 다시 적용할 글입니다(enum 이름은 파서가 걸린 뒤에 읽는다).
             */
            expected<bool, string> ( *_readCommandLineArgument )( const CommandLine& commandLine, GlobalVariableInfo& info );
            /** @brief 지금 값의 해시입니다(`GlobalVariableInfo::computeValueHash`). */
            uint64 ( *_computeValueHash )( const GlobalVariableInfo& info );
            /** @brief 지금 값이 글 @p expected 와 같은지입니다(`GlobalVariableInfo::matchesText`). */
            optional<bool> ( *_matchesText )( const GlobalVariableInfo& info, string_view expected, float32 tolerance );
            /** @brief 수 변수의 지금 값입니다. 수가 아닌 타입은 비었습니다. */
            optional<float64> ( *_getNumberValue )( const GlobalVariableInfo& info );
        };

        /** @brief bool · int32 · float32 처럼 변수에 그대로 저장하는 타입의 처리입니다. */
        template <typename T>
        struct GlobalVariableScalarOps
        {
            static string formatValue( const GlobalVariableInfo& info ) { return GlobalVariableManagerInternal::formatScalar( GlobalVariableManagerInternal::getStorage<T>( info._pData ).loadBits() ); }

            [[nodiscard]] static bool parseValue( GlobalVariableInfo& info, string_view text )
            {
                // 읽지 못하면 값은 그대로다 — "ture" · "enabled" 가 조용히 false 로 들어가지 않게.
                T    value{};
                bool bParsed{ false };
                if constexpr ( std::is_same_v<T, bool> )
                    bParsed = StringUtil::tryParseBool( text, value );
                else if constexpr ( std::is_same_v<T, int32> )
                    bParsed = StringUtil::parseInt( text, value );
                else
                    bParsed = StringUtil::parseFloat( text, value );
                if ( bParsed == false || isOutOfRange( info, value ) )
                    return false;
                GlobalVariableManagerInternal::storeBits<T>( info._pData, value );
                return true;
            }

            [[nodiscard]] static bool isAtDefault( const GlobalVariableInfo& info )
            {
                if ( std::holds_alternative<T>( info._defaultValue ) == false )
                    return GlobalVariableManagerInternal::isAtDefaultByText( info );
                return GlobalVariableManagerInternal::getStorage<T>( info._pData ).loadBits() == std::get<T>( info._defaultValue );
            }

            /** @brief 수 변수의 값 @p value 가 선언한 범위(`GlobalVariableInfo::_range`) 밖이면 true 입니다. bool 은 범위가 없다. */
            [[nodiscard]] static bool isOutOfRange( const GlobalVariableInfo& info, T value )
            {
                if constexpr ( std::is_same_v<T, bool> )
                    return false;
                else
                    return info._range.contains( static_cast<float64>( value ) ) == false;
            }

            static void writeDefault( GlobalVariableInfo& info )
            {
                if ( std::holds_alternative<T>( info._defaultValue ) )
                    GlobalVariableManagerInternal::storeBits<T>( info._pData, std::get<T>( info._defaultValue ) );
            }

            static void addCommandLineArgument( CommandLine& commandLine, const GlobalVariableInfo& info )
            {
                const T defaultValue = std::holds_alternative<T>( info._defaultValue ) ? std::get<T>( info._defaultValue ) : T{};
                commandLine.addArgument<T>( { info._name }, defaultValue );
            }

            [[nodiscard]] static expected<bool, string> readCommandLineArgument( const CommandLine& commandLine, GlobalVariableInfo& info )
            {
                T value{};
                if ( commandLine.tryGetArgument( info._name, value ) == false )
                    return false;
                if ( isOutOfRange( info, value ) )
                {
                    SW_LOG_ERROR_ID( "GlobalVariableManager.OutOfRange", "-%#=%# is outside the declared range [%#, %#] - the value stays %#", info._name.c_str(), value, info._range._minValue,
                                     info._range._maxValue, formatValue( info ).c_str() );
                    return false;
                }
                GlobalVariableManagerInternal::storeBits<T>( info._pData, value );
                return true;
            }

            static uint64 computeValueHash( const GlobalVariableInfo& info )
            {
                const T value = GlobalVariableManagerInternal::getStorage<T>( info._pData ).loadBits();
                if constexpr ( std::is_same_v<T, float32> )
                    return Hash::compute<HashAlgorithm::Local>( value );
                else
                    return static_cast<uint64>( static_cast<int64>( value ) );
            }

            static optional<bool> matchesText( const GlobalVariableInfo& info, string_view expected, float32 tolerance )
            {
                const T current = GlobalVariableManagerInternal::getStorage<T>( info._pData ).loadBits();
                T       value{};
                if constexpr ( std::is_same_v<T, bool> )
                {
                    if ( StringUtil::tryParseBool( expected, value ) == false )
                        return nullopt;
                    return current == value;
                }
                else if constexpr ( std::is_same_v<T, int32> )
                {
                    if ( StringUtil::parseInt( expected, value ) == false )
                        return nullopt;
                    return current == value;
                }
                else
                {
                    if ( StringUtil::parseFloat( expected, value ) == false )
                        return nullopt;
                    return MathUtil::abs( current - value ) <= tolerance;
                }
            }

            static optional<float64> getNumberValue( const GlobalVariableInfo& info )
            {
                if constexpr ( std::is_same_v<T, bool> )
                    return nullopt;
                else
                    return static_cast<float64>( GlobalVariableManagerInternal::getStorage<T>( info._pData ).loadBits() );
            }
        };

        /** @brief 글 변수(`GlobalString`)의 처리입니다. 잠금은 변수가 가진다(`get` · `set`) — 읽는 쪽 코드도 같은 잠금으로만 읽는다. */
        struct GlobalVariableStringOps
        {
            static string formatValue( const GlobalVariableInfo& info )
            {
                return static_cast<const GlobalString*>( info._pData )->get();
            }

            [[nodiscard]] static bool parseValue( GlobalVariableInfo& info, string_view text )
            {
                static_cast<GlobalString*>( info._pData )->set( text );
                return true;
            }

            /** @brief 기본값이 글이 아니면 빈 글과 견준다(`getDefaultValueAsString` 과 같다). */
            [[nodiscard]] static string_view getDefaultText( const GlobalVariableInfo& info )
            {
                return std::holds_alternative<string>( info._defaultValue ) ? string_view( std::get<string>( info._defaultValue ) ) : string_view{};
            }

            [[nodiscard]] static bool isAtDefault( const GlobalVariableInfo& info ) { return static_cast<const GlobalString*>( info._pData )->equals( getDefaultText( info ) ); }

            static void writeDefault( GlobalVariableInfo& info )
            {
                if ( std::holds_alternative<string>( info._defaultValue ) == false )
                    return;
                static_cast<GlobalString*>( info._pData )->set( std::get<string>( info._defaultValue ) );
            }

            static void addCommandLineArgument( CommandLine& commandLine, const GlobalVariableInfo& info )
            {
                string defaultValue = std::holds_alternative<string>( info._defaultValue ) ? std::get<string>( info._defaultValue ) : string{};
                commandLine.addArgument<string>( { info._name }, std::move( defaultValue ) );
            }

            [[nodiscard]] static expected<bool, string> readCommandLineArgument( const CommandLine& commandLine, GlobalVariableInfo& info )
            {
                string value;
                if ( commandLine.tryGetArgument( info._name, value ) == false )
                    return false;
                static_cast<GlobalString*>( info._pData )->set( value );
                StringUtil::wipeSecret( value ); // 명령줄에서 꺼낸 사본이다 — 비밀 변수(`GlobalVariableSecretOps`)도 이 길을 쓴다
                return true;
            }

            static uint64 computeValueHash( const GlobalVariableInfo& info ) { return Hash::compute<HashAlgorithm::Local>( formatValue( info ) ); }

            static optional<bool> matchesText( const GlobalVariableInfo& info, string_view expected, float32 /*tolerance*/ )
            {
                return static_cast<const GlobalString*>( info._pData )->equals( expected );
            }

            static optional<float64> getNumberValue( const GlobalVariableInfo& ) { return nullopt; }
        };

        /**
         * @brief 디스크 경로 변수의 처리입니다. 저장 · 읽기는 글(`GlobalVariableStringOps`)과 같고, 받을 때 절대화한다(빈 글은 "끔" 이라 그대로).
         * @details 명령줄은 `CommandLineDiskPath` 로 등록해 명령줄이 받을 때 절대화하고, 콘솔 · 에디터 · 보류 값은 `parseValue` 가 같은 `AbsolutePath::tryResolve` 로 푼다.
         *          다르지 않은 처리(글 쓰기 · 기본값 · 명령줄 읽기)는 바탕에서 물려받는다.
         */
        struct GlobalVariableDiskPathOps : GlobalVariableStringOps
        {
            [[nodiscard]] static bool parseValue( GlobalVariableInfo& info, string_view text )
            {
                if ( text.empty() )
                    return GlobalVariableStringOps::parseValue( info, text );
                // 기준을 정하기 전에는 상대 경로를 풀 곳이 없어 엄격한 절대 경로만 받는다(`tryMake` 가 상대 경로를 거절한다). 두 길 모두 뿌리 위로 나가는
                // `..`(`/..` · `C:/../x`)는 빈 값이라 결과 검사는 아래 하나다.
                const optional<AbsolutePath>& baseFolder = GlobalVariableManagerInternal::s_pathBaseFolder;
                const optional<AbsolutePath>  resolved   = baseFolder.has_value() ? AbsolutePath::tryResolve( text, *baseFolder ) : AbsolutePath::tryMake( text );
                if ( resolved.has_value() == false )
                    return false;
                return GlobalVariableStringOps::parseValue( info, resolved->str() );
            }

            static void addCommandLineArgument( CommandLine& commandLine, const GlobalVariableInfo& info )
            {
                // 명령줄이 받을 때 절대화한다 - 같은 규칙(CommandLineDiskPath · AbsolutePath::tryResolve)이다. 기본값은 빈 글(끔)만 둔다.
                commandLine.addArgument<CommandLineDiskPath>( { info._name }, CommandLineDiskPath{} );
            }
        };

        /** @brief 비밀 값 변수(`GlobalSecret`)의 처리입니다. 저장은 글과 같고, 글로 바꾸면 가린 글이며 가린 글은 받지 않는다. 나머지는 바탕에서 물려받는다. */
        struct GlobalVariableSecretOps : GlobalVariableStringOps
        {
            static string formatValue( const GlobalVariableInfo& info )
            {
                return static_cast<const GlobalSecret*>( info._pData )->isEmpty() ? string{} : string( GlobalSecret::kMask );
            }

            [[nodiscard]] static bool parseValue( GlobalVariableInfo& info, string_view text )
            {
                return text != GlobalSecret::kMask && GlobalVariableStringOps::parseValue( info, text );
            }

            /** @brief 보이는 글(빈 값은 빈 글, 값이 있으면 가린 글)을 기본값 글과 견준다. */
            [[nodiscard]] static bool isAtDefault( const GlobalVariableInfo& info )
            {
                const string_view visible = static_cast<const GlobalSecret*>( info._pData )->isEmpty() ? string_view{} : GlobalSecret::kMask;
                return visible == getDefaultText( info );
            }

            static uint64         computeValueHash( const GlobalVariableInfo& info ) { return Hash::compute<HashAlgorithm::Local>( formatValue( info ) ); } // 가린 글이라 바뀜을 보지 않는다
            static optional<bool> matchesText( const GlobalVariableInfo&, string_view, float32 ) { return nullopt; }                                        // 값을 글로 견줄 수 없다
        };

        /**
         * @brief enum 변수의 처리입니다. int32 로 읽고 쓰며 실제 크기(`_typeSize`)만큼만 씁니다.
         * @details 글은 열거자 이름(`Vulkan`)이다. 숫자(`2`)는 에디터 · 프리셋 · 사용자 설정이 값을 주고받는 안쪽 글(`formatValue` 도 숫자)이라
         *          `parseValue` 가 받지만, 사람이 치는 명령줄은 받지 않는다(`GlobalVariableInfo::setValueFromCommandLine`).
         */
        struct GlobalVariableEnumOps
        {
            static string formatValue( const GlobalVariableInfo& info ) { return GlobalVariableManagerInternal::formatScalar( GlobalVariableManagerInternal::readEnumValue( info._pData, info._typeSize ) ); }

            [[nodiscard]] static bool parseValue( GlobalVariableInfo& info, string_view text )
            {
                const optional<int64> value = info.tryParseEnumValue( text );
                return value.has_value() && GlobalVariableManagerInternal::writeEnumValue( info._pData, info._typeSize, *value );
            }

            [[nodiscard]] static bool isAtDefault( const GlobalVariableInfo& info )
            {
                if ( std::holds_alternative<int32>( info._defaultValue ) == false )
                    return GlobalVariableManagerInternal::isAtDefaultByText( info );
                return GlobalVariableManagerInternal::readEnumValue( info._pData, info._typeSize ) == std::get<int32>( info._defaultValue );
            }

            /** @brief 숫자 @p value 를 씁니다(`setValue<int32>` · 사용자 설정의 선택지 순번). 글과 같이 열거자 이름표를 건 뒤에는 열거자인 값만 받는다. */
            [[nodiscard]] static bool writeNumber( GlobalVariableInfo& info, int64 value )
            {
                StringBuilder<constant::buffer::kMax32> text;
                text.append( value );
                const optional<int64> checked = info.tryParseEnumValue( text.view() );
                return checked.has_value() && GlobalVariableManagerInternal::writeEnumValue( info._pData, info._typeSize, *checked );
            }

            static void writeDefault( GlobalVariableInfo& info )
            {
                if ( std::holds_alternative<int32>( info._defaultValue ) )
                {
                    // 기본값은 선언(코드)이 준 열거자라 칸에 늘 담긴다
                    [[maybe_unused]] const bool bWritten = GlobalVariableManagerInternal::writeEnumValue( info._pData, info._typeSize, std::get<int32>( info._defaultValue ) );
                    SW_ASSERT( bWritten );
                }
            }

            static void addCommandLineArgument( CommandLine& commandLine, const GlobalVariableInfo& info )
            {
                // 숫자 또는 열거자 이름이라 글로 받는다. 정수로 받으면 `Vulkan` 이 파싱 경고 한 줄과 함께 버려진다.
                commandLine.addArgument<string>( { info._name }, string{} );
            }

            [[nodiscard]] static expected<bool, string> readCommandLineArgument( const CommandLine& commandLine, GlobalVariableInfo& info )
            {
                // 이름은 파서가 있으면 바로 적용하고, 아직 없으면 `applyPendingEnumText` 까지 받아 둔다. 숫자는 적용하지 않고 같은 길로 보내
                // `setValueFromCommandLine` 이 거절 이유와 함께 알린다(명령줄은 열거자 이름만 받는다).
                string text;
                if ( commandLine.tryGetArgument( info._name, text ) == false || text.empty() )
                    return false;
                int32 number{ 0 };
                if ( StringUtil::parseInt( text, number ) == false && parseValue( info, text ) )
                    return true;
                return unexpected( std::move( text ) );
            }

            static uint64 computeValueHash( const GlobalVariableInfo& info ) { return static_cast<uint64>( GlobalVariableManagerInternal::readEnumValue( info._pData, info._typeSize ) ); }

            static optional<bool> matchesText( const GlobalVariableInfo& info, string_view expected, float32 /*tolerance*/ )
            {
                // 열거자 이름으로 견준다 — 명령줄(`-gv_x=`)은 이름만 받으므로 `<Launch>` 가 숫자를 받던 길은 기동이 거절하고, 이름은 여기서 읽지 못해 둘이 엇갈렸다.
                // 이름은 이 변수를 등록한 매니저의 파서가 바꾼다(`setValueFromString` 의 Enum 행과 같은 읽기).
                const optional<int64> value = info.tryParseEnumValue( expected );
                if ( value.has_value() == false )
                    return nullopt;
                return GlobalVariableManagerInternal::readEnumValue( info._pData, info._typeSize ) == *value;
            }

            static optional<float64> getNumberValue( const GlobalVariableInfo& ) { return nullopt; }
        };

        // 타입마다의 처리와 이름이다. 새 타입은 여기 특수화 하나를 더하고, 없으면 아래 표가 컴파일을 멈춘다.
        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::Boolean> : GlobalVariableScalarOps<bool>
        {
            static constexpr const utf8* kName = "Bool";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::Int32> : GlobalVariableScalarOps<int32>
        {
            static constexpr const utf8* kName = "Int32";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::Float> : GlobalVariableScalarOps<float32>
        {
            static constexpr const utf8* kName = "Float";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::String> : GlobalVariableStringOps
        {
            static constexpr const utf8* kName = "String";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::Enum> : GlobalVariableEnumOps
        {
            static constexpr const utf8* kName = "Enum";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::DiskPath> : GlobalVariableDiskPathOps
        {
            static constexpr const utf8* kName = "DiskPath";
        };

        template <>
        struct GlobalVariableTypeOps::Of<GlobalVariableType::Secret> : GlobalVariableSecretOps
        {
            static constexpr const utf8* kName = "Secret";
        };

        /** @brief 타입 처리 테이블입니다. 행은 특수화(`GlobalVariableTypeOps::Of`)에서 나온다. */
        struct GlobalVariableTypeTable
        {
            static constexpr EnumArray<GlobalVariableType, GlobalVariableTypeOps> kArrRow = EnumArray<GlobalVariableType, GlobalVariableTypeOps>::makeEach( []( auto key )
            {
                using Impl = GlobalVariableTypeOps::Of<decltype( key )::value>;
                return GlobalVariableTypeOps{ Impl::kName, &Impl::formatValue, &Impl::parseValue, &Impl::isAtDefault, &Impl::writeDefault, &Impl::addCommandLineArgument, &Impl::readCommandLineArgument,
                                              &Impl::computeValueHash, &Impl::matchesText, &Impl::getNumberValue };
            } );

            static bool isValidType( GlobalVariableType type ) { return static_cast<size_t>( type ) < kEnumCount<GlobalVariableType>; }

            /** @brief @p type 의 행입니다. 등록이 범위 밖 타입을 거절하므로 등록된 변수의 타입은 늘 범위 안이다. */
            static const GlobalVariableTypeOps& getRow( GlobalVariableType type ) { return kArrRow[type]; }
        };
    } // namespace

    // ============================================================================
    // GlobalVariableInfo 구현부
    // ============================================================================

    template <typename T>
    T GlobalVariableInfo::getValue() const
    {
        if ( _pData == nullptr )
            return T{};
        if constexpr ( std::is_same_v<T, bool> )
        {
            return _type == GlobalVariableType::Boolean ? GlobalVariableManagerInternal::getStorage<bool>( _pData ).loadBits() : false;
        }
        else if constexpr ( std::is_same_v<T, int32> )
        {
            if ( _type == GlobalVariableType::Int32 )
                return GlobalVariableManagerInternal::getStorage<int32>( _pData ).loadBits();
            if ( _type == GlobalVariableType::Enum )
                return static_cast<int32>( GlobalVariableManagerInternal::readEnumValue( _pData, _typeSize ) ); // int32 를 넘는 8 바이트 열거자는 `getEnumValue` 로 읽는다
            return 0;
        }
        else
        {
            static_assert( std::is_same_v<T, float32>, "getValue takes bool, int32 or float32 (text goes through getValueAsString)" );
            return _type == GlobalVariableType::Float ? GlobalVariableManagerInternal::getStorage<float32>( _pData ).loadBits() : 0.0f;
        }
    }
    template SW_API bool    GlobalVariableInfo::getValue<bool>() const;
    template SW_API int32   GlobalVariableInfo::getValue<int32>() const;
    template SW_API float32 GlobalVariableInfo::getValue<float32>() const;

    int64 GlobalVariableInfo::getEnumValue() const
    {
        if ( _pData == nullptr || _type != GlobalVariableType::Enum )
            return 0;
        return GlobalVariableManagerInternal::readEnumValue( _pData, _typeSize );
    }

    optional<int64> GlobalVariableInfo::tryParseEnumValue( string_view text ) const
    {
        // 파서는 이 변수를 등록한 매니저의 것이고 enum 표를 가진 쪽(Engine)이 건다. 표는 이름과 열거자인 숫자만 받는다(`EnumInfo::tryParseText`).
        int64                               value{ 0 };
        const GlobalVariableEnumTextParser* pParser = _pEnumTextParser;
        const bool                          bParsed = ( pParser != nullptr && pParser->isBound() ) ? ( *pParser )( _enumType, text, value ) : StringUtil::parseInt64( text, value );
        if ( bParsed == false )
            return nullopt;
        return value;
    }

    /**
     * @brief 현재 값을 문자열로 바꿔 반환합니다. 타입별 변환은 처리 테이블의 행이 맡습니다.
     */
    string GlobalVariableInfo::getValueAsString() const
    {
        if ( _pData == nullptr )
            return "";
        return GlobalVariableTypeTable::getRow( _type )._formatValue( *this );
    }

    bool GlobalVariableInfo::isAtDefault() const
    {
        if ( _pData == nullptr )
            return true; // 둘 다 빈 글이다(`getValueAsString` · `getDefaultValueAsString` 의 빈 변수 값)
        return GlobalVariableTypeTable::getRow( _type )._isAtDefault( *this );
    }

    uint64 GlobalVariableInfo::computeValueHash() const
    {
        return _pData == nullptr ? 0 : GlobalVariableTypeTable::getRow( _type )._computeValueHash( *this );
    }

    optional<bool> GlobalVariableInfo::matchesText( string_view expected, float32 tolerance ) const
    {
        if ( _pData == nullptr )
            return nullopt;
        return GlobalVariableTypeTable::getRow( _type )._matchesText( *this, expected, tolerance );
    }

    optional<float64> GlobalVariableInfo::getNumberValue() const
    {
        if ( _pData == nullptr )
            return nullopt;
        return GlobalVariableTypeTable::getRow( _type )._getNumberValue( *this );
    }

    string GlobalVariableInfo::getDefaultValueAsString() const
    {
        if ( _pData == nullptr )
            return "";
        if ( isTextType() )
            return std::holds_alternative<string>( _defaultValue ) ? std::get<string>( _defaultValue ) : string{};
        // 지금 값과 같은 형식기로 만든다(enum 기본값은 int32 라 `GlobalVariableEnumOps::formatValue` 처럼 숫자 글이다).
        return std::visit(
            []( const auto& value ) -> string
        {
            if constexpr ( std::is_same_v<std::decay_t<decltype( value )>, string> )
                return value;
            else
                return GlobalVariableManagerInternal::formatScalar( value );
        },
            _defaultValue );
    }

    const utf8* GlobalVariableInfo::getTypeName() const
    {
        // enum 타입 이름은 enum 변수에만 있다(`GlobalVariableAutoRegister` 가 다른 타입에는 비워 둔다).
        if ( _enumType.empty() == false )
            return _enumType.c_str();
        return GlobalVariableTypeTable::getRow( _type )._pName;
    }

    template <typename T>
    bool GlobalVariableInfo::setValueWithoutNotify( T assignedValue )
    {
        if ( _pData == nullptr )
            return false;
        if constexpr ( std::is_same_v<T, bool> )
        {
            if ( _type != GlobalVariableType::Boolean )
                return false;
            GlobalVariableManagerInternal::storeBits<bool>( _pData, assignedValue );
        }
        else if constexpr ( std::is_same_v<T, int32> )
        {
            if ( _type == GlobalVariableType::Int32 && GlobalVariableScalarOps<int32>::isOutOfRange( *this, assignedValue ) == false )
                GlobalVariableManagerInternal::storeBits<int32>( _pData, assignedValue );
            else if ( _type == GlobalVariableType::Enum )
                return GlobalVariableEnumOps::writeNumber( *this, assignedValue );
            else
                return false;
        }
        else if constexpr ( std::is_same_v<T, float32> )
        {
            if ( _type != GlobalVariableType::Float || GlobalVariableScalarOps<float32>::isOutOfRange( *this, assignedValue ) )
                return false;
            GlobalVariableManagerInternal::storeBits<float32>( _pData, assignedValue );
        }
        else
        {
            static_assert( std::is_same_v<T, string_view>, "setValueWithoutNotify takes bool, int32, float32 or string_view" );
            // 경로 변수는 받을 때 절대화한다 - 처리 표의 같은 함수로 쓴다(글을 그대로 넣는 갈래를 두지 않는다).
            if ( isTextType() == false )
                return false;
            return GlobalVariableTypeTable::getRow( _type )._parseValue( *this, assignedValue );
        }
        return true;
    }
    template SW_API bool GlobalVariableInfo::setValueWithoutNotify<bool>( bool );
    template SW_API bool GlobalVariableInfo::setValueWithoutNotify<int32>( int32 );
    template SW_API bool GlobalVariableInfo::setValueWithoutNotify<float32>( float32 );
    template SW_API bool GlobalVariableInfo::setValueWithoutNotify<string_view>( string_view );

    void GlobalVariableInfo::notifyValueChanged()
    {
        if ( _onValueChanged.isBound() )
            _onValueChanged( this );
    }

    /**
     * @brief 문자열을 파싱해 *_pData 에 값을 씁니다.
     *
     * 값이 바뀌면 등록된 변경 콜백(_onValueChanged)을 부릅니다. 타입별 파싱은 처리 테이블의 행이 맡고, 읽지 못하면 값은 그대로입니다.
     */
    bool GlobalVariableInfo::setValueFromString( string_view stringValue )
    {
        if ( _pData == nullptr )
            return false;
        if ( GlobalVariableTypeTable::getRow( _type )._parseValue( *this, stringValue ) == false )
            return false;

        notifyValueChanged();
        return true;
    }

    void GlobalVariableManager::setPathBaseFolder( const AbsolutePath& baseFolder )
    {
        GlobalVariableManagerInternal::s_pathBaseFolder = baseFolder;
    }

    expected<void> GlobalVariableInfo::setValueFromCommandLine( string_view stringValue )
    {
        if ( _pData == nullptr )
            return unexpected( Error{ Error::Type::Unsupported, "the variable has no storage to write", _name } );
        // 사람이 쓰는 명령줄은 열거자 이름만 받는다. 숫자는 열거자를 더하거나 순서를 바꾸면 뜻이 달라지고, 변수의 크기보다 큰 수는 조용히 잘려 다른 열거자가 된다.
        int32 number{ 0 };
        if ( _type == GlobalVariableType::Enum && StringUtil::parseInt( stringValue, number ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "takes an enumerator name, not a number (a number changes meaning when enumerators are added or reordered)", _enumType } );
        if ( setValueFromString( stringValue ) )
            return {};
        // 읽지 못한 이유는 타입이 정한다. 호출하는 쪽이 고정 문구로 덮으면 이름 없는 열거자 · 타입 불일치 · 파서 없음이 같은 말로 보인다.
        if ( _type == GlobalVariableType::Enum )
        {
            if ( _pEnumTextParser != nullptr && _pEnumTextParser->isBound() )
                return unexpected( Error{ Error::Type::NotFound, "no enumerator of that name", _enumType } );
            return unexpected( Error{ Error::Type::Unsupported, "no enumerator name table is registered", _enumType } );
        }
        float32    parsedNumber{ 0.0f };
        const bool bNumberType = _type == GlobalVariableType::Int32 || _type == GlobalVariableType::Float;
        const bool bParsed     = bNumberType && StringUtil::parseFloat( stringValue, parsedNumber );
        if ( bParsed && _range.contains( static_cast<float64>( parsedNumber ) ) == false )
        {
            StringBuilder<constant::buffer::kMax128> rangeText;
            rangeText.appendFormat( "[%#, %#]", _range._minValue, _range._maxValue );
            return unexpected( Error{ Error::Type::InvalidArgument, "is outside the declared range of the variable", rangeText.toString() } );
        }
        return unexpected( Error{ Error::Type::InvalidArgument, "cannot be read as the variable type", getTypeName() } );
    }

    /**
     * @brief 등록할 때 지정한 기본값(_defaultValue)으로 되돌립니다.
     */
    void GlobalVariableInfo::resetToDefault()
    {
        if ( _pData == nullptr )
            return;

        GlobalVariableTypeTable::getRow( _type )._writeDefault( *this );

        notifyValueChanged();
    }

    // ============================================================================
    // GlobalVariableManager 구현부
    // ============================================================================

    /**
     * @brief 등록된 모든 전역 변수를 CommandLine 의 허용 인자로 등록합니다.
     *
     * 그래서 커맨드라인에서 -gv_myVar=123 처럼 값을 넘길 수 있습니다.
     */
    void GlobalVariableManager::registerToCommandLine( CommandLine* pCommandLineManager )
    {
        if ( pCommandLineManager == nullptr )
            return;

        // 파싱이 끝난 뒤 등록되는 변수(모듈이 선언한 것)가 보류값을 꺼낼 수 있도록 파서를 잡아 둔다.
        // 표는 잠금 안에서 훑어 사본으로 들고, 커맨드라인 관리자는 잠금 밖에서 부른다(잠금은 잎 잠금, 결정 5-3).
        vector<GlobalVariableInfo*> listInfo;
        {
            scoped_lock<spin_lock> lock{ _mutex };
            _pCommandLine = pCommandLineManager;
            collectVariablesLocked( listInfo );
        }
        for ( GlobalVariableInfo* pInfo : listInfo )
        {
            GlobalVariableTypeTable::getRow( pInfo->_type )._addCommandLineArgument( *pCommandLineManager, *pInfo );
        }
    }

    /**
     * @brief 파싱된 커맨드라인 인자 값을 읽어 등록된 전역 변수에 바로 반영합니다.
     *
     * 문자열로 다시 바꿨다가 파싱하는 과정 없이 타입별 행이 원시 포인터(*_pData)에 값을 넣고, 여기서 변경 알림 콜백을 부릅니다.
     * 지금 읽을 수 없는 글(파서가 아직 없는 enum 이름)은 `applyPendingEnumText` 까지 받아 둡니다.
     */
    void GlobalVariableManager::updateFromCommandLine( const CommandLine* pCommandLineManager )
    {
        if ( pCommandLineManager == nullptr )
            return;

        // 표는 잠금 안에서 사본으로 훑고, 값 읽기 · 변경 알림(콜백)은 잠금 밖에서 한다. 콜백이 이 관리자를 다시 부르면 같은 잠금에 멈추기 때문이다.
        // 놓은 뒤 쓰는 포인터는 등록 해제가 방송 중에 오지 않아야 유효하다(`ScopedGlobalVariableBroadcast` 가 단언한다).
        const ScopedGlobalVariableBroadcast broadcast{ _broadcastCount };
        vector<GlobalVariableInfo*>         listInfo;
        collectVariables( listInfo );
        vector<pair<string, string>> listPendingText;
        for ( GlobalVariableInfo* const pInfo : listInfo )
        {
            expected<bool, string> applied = GlobalVariableTypeTable::getRow( pInfo->_type )._readCommandLineArgument( *pCommandLineManager, *pInfo );
            if ( applied.has_value() == false )
                listPendingText.emplace_back( pInfo->_name, std::move( applied ).error() );
            else if ( *applied )
                pInfo->notifyValueChanged();
        }
        if ( listPendingText.empty() )
            return;
        scoped_lock<spin_lock> lock{ _mutex };
        for ( auto& [name, text] : listPendingText )
        {
            _mapPendingEnumText[name] = std::move( text );
        }
    }

    /**
     * @brief 새 전역 변수를 매니저에 등록합니다.
     *
     * std::unique_lock 을 잡아 동시 등록 경쟁을 막고, string_view 로 조회해 불필요한 string 을 만들지 않고 이미 있는지 확인합니다.
     */
    bool GlobalVariableManager::registerStorage( const GlobalVariableDesc& desc )
    {
        if ( desc._name.empty() || desc._pData == nullptr )
            return false;
        if ( GlobalVariableTypeTable::isValidType( desc._type ) == false )
        {
            SW_LOG_WARNING_ID( "GlobalVariableManager.VariableNoValidType", "Variable %# has no valid type (%#).", desc._name, static_cast<uint32>( desc._type ) );
            return false;
        }

        unique_lock<spin_lock> lock{ _mutex };
        if ( ContainerUtil::find( _mapVariable, desc._name ) != _mapVariable.end() )
        {
            lock.unlock(); // 잠금은 잎이다 — 로그는 놓은 뒤에 쓴다
            RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, "Global variable", desc._name, nullptr, DuplicateNamePolicy::Reject );
            return false;
        }

        string stringName{ desc._name };

        // 맵이 아니라 이 객체가 주소의 주인이다. 맵이 재할당돼도 findVariable 이 내준 포인터가 유효하려면, 값이 밀집
        // 배열 안에 있으면 안 된다.
        unique_ptr<GlobalVariableInfo> pInfo = make_unique<GlobalVariableInfo>();
        pInfo->_name                         = stringName;
        pInfo->_type                         = desc._type;
        pInfo->_pData                        = desc._pData;
        pInfo->_defaultValue                 = desc._defaultValue;
        pInfo->_description                  = string{ desc._description };
        pInfo->_enumType                     = string{ desc._enumType };
        pInfo->_moduleName                   = string{ desc._moduleName };
        pInfo->_typeSize                     = desc._typeSize;
        pInfo->_range                        = desc._range;
        pInfo->_bTestOnly                    = desc._bTestOnly;
        pInfo->_pEnumTextParser              = desc._type == GlobalVariableType::Enum ? &_enumTextParser : nullptr;

        GlobalVariableInfo* pInserted = pInfo.get();
        _mapVariable.emplace( stringName, std::move( pInfo ) );
        _registrationGeneration.fetch_add( 1, std::memory_order_release );
        const CommandLine* pCommandLine = _pCommandLine;
        lock.unlock(); // 잠금은 잎이다. 명령줄 조회 · 값 쓰기 · 변경 콜백 · 경고 로그는 놓은 뒤에 한다

        // 모듈(EditorModule · SWGame)이 선언한 변수는 명령줄 파싱이 끝난 뒤 여기로 오고, 그 값은 명령줄의 보류표에 남아 있다.
        // 등록 직후 꺼내 적용하지 않으면 `-gv_editorPanelDump=25` 같은 모듈 스위치가 조용히 무시된다. 엔진 변수는
        // registerToCommandLine 전에 등록되므로 updateFromCommandLine 이 맡는다.
        if ( pCommandLine == nullptr )
            return true;
        string pendingValue;
        if ( pCommandLine->tryGetPendingGlobalValue( stringName, pendingValue ) == false )
            return true;
        // 타입에 맞지 않는 값은 경고한다. 값을 빠뜨린 `-gv_editorPanelDump`(보류표에 "true")가 int 변수에서 조용히 실패하지 않게.
        // 변경 알림은 setValueFromCommandLine 이 부른다.
        const expected<void> result = pInserted->setValueFromCommandLine( pendingValue );
        if ( result.has_value() == false )
            SW_LOG_WARNING_ID( "GlobalVariableManager.Ignored", "-%#=%# : %#. Ignored", stringName.c_str(), pendingValue.c_str(), result.error() );
        return true;
    }

    /**
     * @brief DLL · 모듈이 로드될 때 정적 초기화로 연결된 체인(pHead)의 변수들을 각자 등록자에 찍힌 모듈 이름으로 한꺼번에 등록합니다.
     */
    void GlobalVariableManager::registerPendingVariables( const GlobalVariableAutoRegister* pHead )
    {
        const GlobalVariableAutoRegister* pCurrent = pHead;
        while ( pCurrent != nullptr )
        {
            // 이름 중복 · 모르는 형식은 registerVariable 이 경고로 남긴다 — 나머지 변수는 이어서 등록한다.
            (void)registerStorage( pCurrent->_desc );
            pCurrent = pCurrent->_pNext;
        }
    }

    /**
     * @brief 특정 모듈(예: 언로드되는 SWGame.dll, EditorModule.dll)에 속한 전역 변수들을 한꺼번에 해제합니다.
     *
     * 모듈을 언로드할 때 댕글링 포인터에 접근하지 않도록 반드시 불러야 합니다(핫 리로드 안전성).
     */
    void GlobalVariableManager::unregisterVariablesByModule( string_view moduleName )
    {
        // 방송(updateFromCommandLine · resetAllToDefault)은 잠금을 놓고 정보 포인터로 값을 쓰고 콜백을 부른다. 그 사이에 지우면 해제된 칸을 쓴다.
        SW_LOG_ASSERT( _broadcastCount.load() == 0, "unregisterVariablesByModule( %# ) called while variables are being broadcast (from a value-changed callback or another thread)", moduleName );
        unique_lock<spin_lock> lock{ _mutex };
        ContainerUtil::removeIf( _mapVariable, [moduleName]( const auto& entry )
        { return string_view{ entry.second->_moduleName } == moduleName; } );
        // 지운 것이 없어도 올린다 — 언로드는 드물고, 캐시한 포인터를 버리게 하는 쪽이 안전하다.
        _registrationGeneration.fetch_add( 1, std::memory_order_release );
    }

    /**
     * @brief 이름으로 변수를 찾아 문자열 값을 파싱해 설정합니다.
     */
    bool GlobalVariableManager::setValueFromString( string_view name, string_view stringValue )
    {
        GlobalVariableInfo* pInfo = findVariable( name );
        if ( pInfo != nullptr )
            return pInfo->setValueFromString( stringValue );
        return false;
    }

    /**
     * @brief 특정 변수를 기본값으로 되돌립니다.
     */
    bool GlobalVariableManager::resetToDefault( string_view name )
    {
        GlobalVariableInfo* pInfo = findVariable( name );
        if ( pInfo != nullptr )
        {
            pInfo->resetToDefault();
            return true;
        }
        return false;
    }

    /**
     * @brief 등록된 모든 변수를 기본값으로 되돌립니다.
     */
    void GlobalVariableManager::resetAllToDefault()
    {
        // 1단계: unique_lock 안에서 값만 직접 되돌리고, 부를 콜백 목록을 모은다
        const ScopedGlobalVariableBroadcast                              broadcast{ _broadcastCount };
        vector<pair<GlobalVariableChangedDelegate, GlobalVariableInfo*>> listPendingCallback;
        {
            unique_lock<spin_lock> lock{ _mutex };
            for ( auto& [name, info] : _mapVariable )
            {
                if ( info->_pData == nullptr )
                    continue;

                GlobalVariableTypeTable::getRow( info->_type )._writeDefault( *info );

                if ( info->_onValueChanged.isBound() )
                    listPendingCallback.push_back( { info->_onValueChanged, info.get() } );
            }
        } // unique_lock 해제

        // 2단계: 락 밖에서 콜백을 부른다(재진입 안전)
        for ( auto& [delegate, pInfo] : listPendingCallback )
        {
            delegate( pInfo );
        }
    }

    void GlobalVariableManager::setEnumTextParser( const GlobalVariableEnumTextParser& parser )
    {
        _enumTextParser = parser;
    }

    bool GlobalVariableManager::applyPendingEnumText()
    {
        // 표는 잠금 안에서 통째로 넘겨받는다. 쓰기(updateFromCommandLine)가 잠금 안이므로 읽기도 그래야 한다.
        unordered_map<string, string> mapPendingEnumText;
        {
            scoped_lock<spin_lock> lock{ _mutex };
            mapPendingEnumText = std::move( _mapPendingEnumText );
            _mapPendingEnumText.clear();
        }
        bool bAllApplied{ true };
        for ( const auto& [name, text] : mapPendingEnumText )
        {
            GlobalVariableInfo*  pInfo  = findVariable( name );
            const expected<void> result = pInfo != nullptr ? pInfo->setValueFromCommandLine( text )
                                                           : expected<void>{ unexpected( Error{ Error::Type::NotFound, "no variable of that name is registered" } ) };
            if ( result.has_value() )
                continue;
            SW_LOG_ERROR_ID( "GlobalVariable.EnumTextNotApplied", "-%#=%# : not applied, %#", name.c_str(), text.c_str(), result.error() );
            bAllApplied = false;
        }
        return bAllApplied;
    }

    GlobalVariableInfo* GlobalVariableManager::findVariable( string_view name )
    {
        shared_lock<spin_lock> lock{ _mutex };
        const auto             iter = ContainerUtil::find( _mapVariable, name );
        if ( iter != _mapVariable.end() )
            return iter->second.get();
        return nullptr;
    }

    GlobalVariableInfo* GlobalVariableManager::findVariableByStorage( const void* pData )
    {
        shared_lock<spin_lock> lock{ _mutex };
        for ( const auto& [name, pInfo] : _mapVariable )
        {
            if ( pInfo->_pData == pData )
                return pInfo.get();
        }
        return nullptr;
    }

    void GlobalVariableManager::collectVariables( vector<GlobalVariableInfo*>& outListVariable ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        collectVariablesLocked( outListVariable );
    }

    void GlobalVariableManager::collectVariablesLocked( vector<GlobalVariableInfo*>& outListVariable ) const
    {
        outListVariable.clear();
        outListVariable.reserve( _mapVariable.size() );
        for ( const auto& [name, pInfo] : _mapVariable )
        {
            outListVariable.push_back( pInfo.get() );
        }
    }

    // ============================================================================
    // GlobalVariableAutoRegister 구현부
    // ============================================================================

    GlobalVariableAutoRegister::GlobalVariableAutoRegister( GlobalVariableDesc desc ) noexcept
        : _desc{ std::move( desc ) }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    SW_DEFINE_REGISTRY( GlobalVariableAutoRegister::getChain, RegistrationChain<GlobalVariableAutoRegister> )
} // namespace sw
