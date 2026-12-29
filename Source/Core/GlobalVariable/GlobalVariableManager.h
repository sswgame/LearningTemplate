/**
 * @file GlobalVariableManager.h
 * @brief 인게임 치트 · 디버그 변수 · 환경 설정 같은 전역 변수를 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include <variant>

namespace sw
{
    /** @brief 커맨드라인 파서. registerToCommandLine / updateFromCommandLine 에 넘깁니다. */
    class CommandLine;

    /** @brief 등록된 전역 변수 한 항목입니다. */
    struct GlobalVariableInfo;
    SW_DECLARE_DELEGATE( void, GlobalVariableChangedDelegate, GlobalVariableInfo* );
    /** @brief enum 타입 이름과 글(열거자 이름 또는 열거자인 숫자)을 받아 값을 냅니다. 모르는 이름 · 열거자가 아닌 숫자면 false 입니다. 8 바이트 enum 이 있어 int64 다. */
    SW_DECLARE_DELEGATE( bool, GlobalVariableEnumTextParser, string_view, string_view, int64& );

    /**
     * @brief 수 전역 변수(int32 · float32)가 받는 값의 범위(양 끝 포함)입니다. 범위 정의 매크로(`SW_GLOBAL_VARIABLE_RANGE`)가 적습니다.
     * @details 값을 받는 입구(명령줄 · 콘솔 · 에디터 · 프리셋 · `GlobalVariableInfo::setValue`)가 밖의 값을 거절하고 지금 값을 그대로 둔다. 그래서 읽는 쪽은 자르지 않는다.
     *          언리얼 콘솔 변수는 범위가 없어 읽는 쪽마다 자르고, Godot 프로젝트 설정의 `PROPERTY_HINT_RANGE` 는 편집기 힌트라 명령줄 값을 막지 않는다.
     */
    struct GlobalVariableRange
    {
        float64 _minValue{ -std::numeric_limits<float64>::infinity() };
        float64 _maxValue{ std::numeric_limits<float64>::infinity() };

        /** @brief @p value 가 범위 안이면 true 입니다. NaN 은 범위 밖이다. */
        [[nodiscard]] constexpr bool contains( float64 value ) const { return _minValue <= value && value <= _maxValue; }
    };

    // ------------------------------------------------------------------------------
    // 1) GlobalVariableType / GlobalVariableInfo. 이름, 타입, 기본값, 콜백을 정의한다.
    // ------------------------------------------------------------------------------
    /**
     * @brief 전역 변수의 저장 타입입니다. Enum 은 int32 로 저장합니다.
     * @details 타입마다 다른 처리(문자열 변환 · 파싱 · 기본값 쓰기 · 명령줄 인자)는 `GlobalVariableManager.cpp` 의 처리 테이블에 타입당 한 행으로
     *          모여 있습니다. 새 타입은 여기 열거자 하나와 그 테이블의 행 하나, 에디터 위젯 테이블(`GlobalVariablesPanel.cpp`)의 행 하나를 더합니다.
     *          처리 테이블은 `EnumArray::makeKeyed` 라 행 수 · 순서가 틀리면 컴파일되지 않습니다.
     */
    enum class GlobalVariableType : uint8
    {
        Boolean,
        Int32,
        Float,
        String,
        Enum,
        DiskPath, ///< 디스크 경로(`GlobalDiskPath`) - 글을 받을 때 기동 기준 폴더로 한 번 절대화한다(R5). 저장은 `sw::string`
        Secret,   ///< 비밀 값(`GlobalSecret`) - 글로 바꾸는 길(`getValueAsString` - 콘솔 · 로그 · 프리셋 · 시나리오 보고)은 늘 `GlobalSecret::kMask` 다
        /** @brief 열거자 수입니다. 변수의 타입이 아니며 `registerVariable` 이 거절합니다. */
        Count,
    };

    /**
     * @brief C++ 타입 → 전역 변수 저장 타입입니다. 정의 매크로가 첫 인자(타입)로 고릅니다. 특수화가 없는 타입은 컴파일 오류입니다.
     * @details `StorageType` 은 등록 정보의 기본값(`std::variant`)에 담는 타입입니다. enum 칸의 바이트 수는 `GlobalVariableDesc::make` 가 `sizeof` 로 읽는다.
     */
    template <typename T, typename = void>
    struct GlobalVariableTraits;

    /** @brief bool 변수입니다. */
    template <>
    struct GlobalVariableTraits<bool>
    {
        using StorageType                         = bool;
        static constexpr GlobalVariableType kType = GlobalVariableType::Boolean;
    };

    /** @brief int32 변수입니다. */
    template <>
    struct GlobalVariableTraits<int32>
    {
        using StorageType                         = int32;
        static constexpr GlobalVariableType kType = GlobalVariableType::Int32;
    };

    /** @brief float32 변수입니다. */
    template <>
    struct GlobalVariableTraits<float32>
    {
        using StorageType                         = float32;
        static constexpr GlobalVariableType kType = GlobalVariableType::Float;
    };

    /**
     * @brief 문자열 전역 변수의 C++ 형식입니다(`SW_GLOBAL_VARIABLE( GlobalString, gv_x, "", "…" )`). 값은 잠금 안에서 사본으로만 꺼낸다(`get`).
     * @details 콘솔 · 에디터 · 명령줄이 다른 스레드에서 값을 바꾸면 버퍼가 다시 잡힌다. 예전에는 보통 `sw::string` 전역이라 쓰는 쪽만 잠갔고, 렌더 스레드가
     *          `string_view` 로 쥔 값이 해제된 버퍼를 가리켰다(`gv_renderPipeline`). 그래서 참조 · 뷰를 내주는 길(암시 변환 · `c_str` · 비교 연산)을 두지 않아
     *          직접 읽기가 컴파일되지 않는다. 자주 읽는 쪽은 일 하나(프레임 · 요청)마다 `get` 을 한 번 불러 그 사본을 쓴다 — 언리얼 `TAutoConsoleVariable` 이
     *          렌더 스레드 값을 따로 두는 것과 같은 몫이다. 잠금은 변수마다 하나고 잎 잠금이다(안에서 아무것도 부르지 않는다).
     */
    class GlobalString
    {
    public:
        using Storage = GlobalString; ///< 칸 주소의 형식(`GlobalVariableUtil::getData`). 파생(경로 · 비밀)은 제 형식으로 다시 밝힌다

        /** @brief 빈 글입니다. */
        GlobalString() = default;
        /** @brief 정의 매크로의 기본값(`type name = ( "…" )`)을 받습니다. 매크로가 복사 초기화로 쓰므로 explicit 이 아니다. */
        GlobalString( const utf8* pValue ) noexcept // NOLINT(misc-explicit-constructor) — 정적 초기화에서 던질 길은 메모리 부족뿐이다(`StaticAutoRegisterSite`)
            : _value{ pValue }
            , _generation{ 0 }
        {
        }
        /** @brief 복사를 금지합니다(변수는 등록 주소로 찾는다). */
        GlobalString( const GlobalString& ) = delete;
        /** @brief 복사 대입을 금지합니다. 값은 `set` 으로 바꾼다. */
        GlobalString& operator=( const GlobalString& ) = delete;

        /** @brief 지금 값의 사본입니다. 다른 스레드가 값을 바꿔도 사본은 온전하다. */
        [[nodiscard]] string get() const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            return _value;
        }

        /** @brief 값을 바꿉니다. 변경 콜백은 부르지 않습니다(콜백이 필요하면 `GlobalVariableInfo::setValue<string_view>`). */
        void set( string_view value )
        {
            string newValue{ value }; // 할당 · 옛 버퍼 해제는 잠금 밖에서 한다
            {
                UniqueLock<shared_mutex> lock{ _mutex };
                _value.swap( newValue );
                _generation.fetch_add( 1, std::memory_order_release );
            }
            Memory::secureZero( newValue.data(), newValue.size() ); // 옛 값이 비밀(`GlobalSecret`)일 수 있다 — 버퍼를 놓기 전에 지운다
        }

        /** @brief 값을 바꿀 때마다 오르는 세대입니다. 사본을 캐시한 쪽(프레임마다 보는 HUD)은 이것만 견주고 바뀐 때만 `get` 한다. */
        [[nodiscard]] uint32 getGeneration() const { return _generation.load( std::memory_order_acquire ); }

        /** @brief 값이 @p other 와 같으면 true 입니다. 사본을 만들지 않는다(기본값 비교처럼 프레임마다 견주는 쪽). */
        [[nodiscard]] bool equals( string_view other ) const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            return string_view( _value ) == other;
        }

        /** @brief 값이 비었으면 true 입니다. 사본을 만들지 않는다(비밀 변수가 값이 있는지만 볼 때). */
        [[nodiscard]] bool isEmpty() const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            return _value.empty();
        }

    protected:
        /** @brief 지금 값을 @p outSecret 에 담습니다. 앞 값은 지운다. */
        void copyTo( SecretBuffer& outSecret ) const
        {
            ScopedSharedLock<shared_mutex> lock{ _mutex };
            outSecret.assign( _value.data(), _value.size() );
        }
        /** @brief 값을 지우고 비웁니다. */
        void secureZero()
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            Memory::secureZero( _value.data(), _value.size() );
            _value.clear();
            _generation.fetch_add( 1, std::memory_order_release );
        }

    private:
        mutable shared_mutex _mutex;
        string _value        SW_GUARDED_BY( _mutex );
        atomic<uint32>       _generation; ///< `set` · `secureZero` 마다 하나 오른다(처음 0)
    };

    /** @brief 문자열 변수입니다. */
    template <>
    struct GlobalVariableTraits<GlobalString>
    {
        using StorageType                         = string;
        static constexpr GlobalVariableType kType = GlobalVariableType::String;
    };

    /**
     * @brief 디스크 경로 전역 변수의 C++ 형식입니다(`SW_TEST_GLOBAL_VARIABLE( GlobalDiskPath, gv_x, "", "…" )`). 읽기 · 쓰기는 `GlobalString` 과 같다(`get` · `set`).
     * @details 명령줄 · 콘솔 · 에디터 · 보류 값 모두 받을 때 `AbsolutePath::tryResolve` 로 기동 기준 폴더(`GlobalVariableManager::setPathBaseFolder`)에서 절대화한다.
     *          그래서 값은 늘 비었거나 절대 경로다 - 예전 `sw::string` 경로 변수는 쓰는 순간의 작업 폴더로 풀렸다. 멤버를 더하지 않는다(저장 칸이 `GlobalString` 그대로다).
     */
    class GlobalDiskPath : public GlobalString
    {
    public:
        using Storage = GlobalDiskPath;

        using GlobalString::GlobalString;
        GlobalDiskPath() = default;

        /** @brief 값을 디스크 경로로 읽습니다. 값이 비면 빈 경로입니다(받을 때 절대 경로로 세웠다). */
        [[nodiscard]] AbsolutePath getPath() const { return AbsolutePath::tryMake( get() ).value_or( AbsolutePath{} ); }
    };

    /** @brief 디스크 경로 변수입니다. 저장은 `GlobalString` 이다. */
    template <>
    struct GlobalVariableTraits<GlobalDiskPath>
    {
        using StorageType                         = string;
        static constexpr GlobalVariableType kType = GlobalVariableType::DiskPath;
    };

    /**
     * @brief 비밀 값(토큰 · 비밀번호) 전역 변수의 C++ 형식입니다(`SW_TEST_GLOBAL_VARIABLE( GlobalSecret, gv_x, "", "…" )`). 값은 이 변수를 선언한 코드만 `reveal` 로 읽는다.
     * @details 비밀인지는 이름 짐작이 아니라 선언의 형식이 정한다. 이름으로 찾는 길(`GlobalVariableInfo`)은 값이 있으면 `kMask`, 없으면 빈 글만 내고, 콘솔은 값을 쓴 줄을
     *          가린다. 가린 글을 도로 쓰면(프리셋 · 되돌리기) 거절한다 - 받으면 진짜 비밀이 `***` 로 바뀐다.
     *          꺼낸 사본은 지우는 그릇(`SecretBuffer`)이라 읽는 쪽이 지우기를 잊을 수 없다. 언리얼 콘솔 변수에는 이 자리가 없어 .NET `SecureString` 의 쓰고 나면 지우기를 따른다.
     */
    class GlobalSecret : public GlobalString
    {
    public:
        static constexpr string_view kMask = "***"; ///< 비밀 값 대신 보이는 글
        using Storage                      = GlobalSecret;

        using GlobalString::GlobalString;
        GlobalSecret() = default;
        ~GlobalSecret() { secureZero(); }

        /** @brief 평문 사본을 내는 바탕의 `get` 을 막습니다. 값은 `reveal`, 있는지는 `isEmpty` 로 본다. */
        string get() const = delete;
        /** @brief 지금 값의 사본입니다. 사본은 사라질 때 지워진다. */
        [[nodiscard]] SecretBuffer reveal() const
        {
            SecretBuffer secret;
            copyTo( secret );
            return secret;
        }
    };

    /** @brief 비밀 값 변수입니다. 저장은 `GlobalString` 이다. */
    template <>
    struct GlobalVariableTraits<GlobalSecret>
    {
        using StorageType                         = string;
        static constexpr GlobalVariableType kType = GlobalVariableType::Secret;
    };

    /** @brief enum 변수입니다. 기본값은 int32 이고 값은 실제 크기(`sizeof`)만큼만 씁니다(칸에 담기지 않는 수는 거절, 8 바이트 값은 `GlobalVariableInfo::getEnumValue`). */
    template <typename T>
    struct GlobalVariableTraits<T, std::enable_if_t<std::is_enum_v<T>>>
    {
        static_assert( sizeof( T ) <= sizeof( int64 ), "global variable enum is wider than 8 bytes" );
        using StorageType                         = int32;
        static constexpr GlobalVariableType kType = GlobalVariableType::Enum;
    };

    /** @brief 값 변수 칸의 원자 형식입니다. bool · int32 · float32 는 그대로, enum 은 크기가 같은 정수다(관리자가 크기만 보고 읽고 쓴다). */
    template <typename T, typename = void>
    struct GlobalValueBits
    {
        using Type = T;
    };
    template <typename T>
    struct GlobalValueBits<T, std::enable_if_t<std::is_enum_v<T>>>
    {
        using Type = std::conditional_t<sizeof( T ) == 1, uint8, std::conditional_t<sizeof( T ) == 2, uint16, std::conditional_t<sizeof( T ) == 4, int32, int64>>>;
    };

    /**
     * @brief 관리자(.cpp)가 칸에 값을 바로 쓸 때 내는 열쇠입니다. 관리자는 범위(`GlobalVariableInfo::_range`)를 본 뒤에만 쓴다.
     * @details 열쇠 없이 쓰는 공개 함수가 있으면 `gv_x.storeBits( v )` 가 범위 변수(`GlobalRangedValue`)의 `trySet` 을 비켜 간다. 열쇠는 관리자 .cpp 의 `PassKeyAccess` 한 줄만 낸다.
     */
    class GlobalValueStoreKey final : public PassKey
    {
        friend class PassKeyAccess<GlobalValueStoreKey>;

        explicit GlobalValueStoreKey() = default;
    };

    /**
     * @brief 값 전역 변수의 저장 칸 바탕입니다. 관리자(.cpp)는 C++ 형식을 모른 채 이 형식으로만 읽고 쓴다(enum 은 크기별 정수 칸).
     * @details 순서 없는(relaxed) 원자 읽기 · 쓰기다. 변수끼리 순서를 맞출 일이 없고, 4 바이트 relaxed 읽기는 보통 읽기와 같은 명령이다.
     *          쓰기는 파생 형식(대입 · `trySet`)과 열쇠를 든 관리자만 한다.
     */
    template <typename TBits>
    class GlobalValueStorage
    {
    public:
        [[nodiscard]] TBits loadBits() const { return _bits.load( std::memory_order_relaxed ); }
        /** @brief 관리자의 쓰기입니다. 범위는 부른 쪽이 이미 봤다. */
        void storeBits( const GlobalValueStoreKey& /*key*/, TBits bits ) { storeBits( bits ); }

    protected:
        explicit GlobalValueStorage( TBits bits ) noexcept
            : _bits{ bits }
        {
        }
        void storeBits( TBits bits ) { _bits.store( bits, std::memory_order_relaxed ); }

    private:
        atomic<TBits> _bits;
    };

    /**
     * @brief bool · int32 · float32 · enum 전역 변수의 C++ 형식입니다. 정의 매크로가 첫 인자(`bool` …)를 이 형식으로 감싸 맨 변수로는 선언되지 않는다.
     * @details 콘솔 · 에디터 · 명령줄이 다른 스레드에서 값을 쓰고 게임 · 렌더 · 작업 스레드가 읽는다. 맨 변수면 그 경쟁이 정의되지 않은 동작이라 칸을 원자로 둔다.
     *          읽기는 암시 변환(`if ( gv_x )`), 쓰기는 대입(`gv_x = 3`)이라 `std::atomic` 처럼 쓴다. 주소(`&gv_x` → `int32*`)와 복합 대입(`+=`)은 컴파일되지 않는다.
     *          언리얼 `TAutoConsoleVariable` 은 렌더 스레드 사본(`GetValueOnRenderThread`)을 따로 두지만, 이 엔진은 렌더러가 값을 프레임 설정 사본
     *          (`RenderFrameSettings`)으로 받으므로 스레드별 읽기 대신 원자 칸 하나로 둔다. 한 일 안에서 같은 값을 여러 번 쓰면 지역 변수에 한 번 읽어 둔다.
     */
    template <typename T>
    class GlobalValue final : public GlobalValueStorage<typename GlobalValueBits<T>::Type>
    {
        static_assert( std::is_same_v<T, bool> || std::is_same_v<T, int32> || std::is_same_v<T, float32> || std::is_enum_v<T>, "GlobalValue takes bool, int32, float32 or an enum" );

    public:
        using Bits    = typename GlobalValueBits<T>::Type;
        using Storage = GlobalValueStorage<Bits>;

        /** @brief 정의 매크로의 기본값(`type name = ( value )`)을 받습니다. 매크로가 복사 초기화로 쓰므로 explicit 이 아니다. */
        GlobalValue( T value ) noexcept // NOLINT(misc-explicit-constructor)
            : Storage{ toBits( value ) }
        {
        }
        /** @brief 복사를 금지합니다(변수는 등록 주소로 찾는다). */
        GlobalValue( const GlobalValue& ) = delete;
        /** @brief 변수끼리의 대입을 금지합니다. 값은 `T` 로 꺼내 대입한다. */
        GlobalValue& operator=( const GlobalValue& ) = delete;

        /** @brief 지금 값입니다. */
        operator T() const { return fromBits( this->loadBits() ); } // NOLINT(misc-explicit-constructor)
        /** @brief 값을 바꿉니다. 변경 콜백은 부르지 않습니다(콜백이 필요하면 `GlobalVariableInfo::setValue`). */
        GlobalValue& operator=( T value )
        {
            this->storeBits( toBits( value ) );
            return *this;
        }

    private:
        static Bits toBits( T value )
        {
            if constexpr ( std::is_enum_v<T> )
                return static_cast<Bits>( static_cast<std::underlying_type_t<T>>( value ) );
            else
                return value;
        }
        static T fromBits( Bits bits )
        {
            if constexpr ( std::is_enum_v<T> )
                return static_cast<T>( static_cast<std::underlying_type_t<T>>( bits ) );
            else
                return bits;
        }
    };

    /**
     * @brief 받는 값의 범위가 있는 int32 · float32 전역 변수(`SW_GLOBAL_VARIABLE_RANGE`)의 C++ 형식입니다. 범위는 이 칸이 들고, 코드가 값을 쓰는 길은 `trySet` 하나다.
     * @details 대입(`gv_x = 3`)은 컴파일되지 않는다. 대입은 실패를 돌려줄 수 없어서 범위 밖 값을 조용히 넣거나 버리게 된다. 관리자 입구(콘솔 · 명령줄 · 에디터)도 같은 범위로
     *          거절하고 값을 그대로 둔다(등록자가 이 칸에서 범위를 읽는다). 언리얼 콘솔 변수(`TConsoleVariableData::SetValue`)는 범위 없이 값을 넣어 읽는 쪽마다 자르는데,
     *          여기서는 범위를 선언 한 곳에 두고 모든 쓰기 길이 그 범위로 거절한다. 범위 없는 변수(`GlobalValue<T>`)의 대입은 그대로다.
     */
    template <typename T>
    class GlobalRangedValue final : public GlobalValueStorage<T>
    {
        static_assert( std::is_same_v<T, int32> || std::is_same_v<T, float32>, "GlobalRangedValue takes int32 or float32" );

    public:
        using Storage = GlobalValueStorage<T>; ///< 관리자는 범위 없는 칸과 같은 바탕으로 읽고 쓴다(`GlobalVariableUtil::getData`)

        /** @brief 정의 매크로의 기본값과 범위를 받습니다. 기본값이 범위 안인지는 매크로의 `static_assert` 가 본다. */
        GlobalRangedValue( T value, const GlobalVariableRange& range ) noexcept
            : GlobalValueStorage<T>{ value }
            , _range{ range }
        {
        }
        GlobalRangedValue( const GlobalRangedValue& )            = delete;
        GlobalRangedValue& operator=( const GlobalRangedValue& ) = delete;
        /** @brief 대입은 범위 밖 값을 알릴 길이 없어 막는다. `trySet` 을 쓴다. */
        GlobalRangedValue& operator=( T value ) = delete;

        /** @brief 지금 값입니다. */
        operator T() const { return this->loadBits(); } // NOLINT(misc-explicit-constructor)
        /** @brief @p value 가 범위 안이면 쓰고 true 입니다. 범위 밖(NaN 포함)이면 값을 그대로 두고 false 입니다. 변경 콜백은 부르지 않는다. */
        [[nodiscard]] bool trySet( T value )
        {
            if ( _range.contains( static_cast<float64>( value ) ) == false )
                return false;
            this->storeBits( value );
            return true;
        }
        /** @brief 선언한 범위입니다. */
        const GlobalVariableRange& getRange() const { return _range; }

    private:
        const GlobalVariableRange _range;
    };

    /**
     * @brief 정의 매크로의 첫 인자(@p T)로 선언할 C++ 형식입니다. 글 형식(`GlobalString` 계열)은 그대로, 나머지는 `GlobalValue<T>` 다.
     * @details 매크로 첫 인자는 `bool` · enum 이름 그대로 둔다. `#type` 이 enum 이름이 되고, 스크립트(`launch-args` · 배포 검사)가 그 글을 읽는다.
     */
    template <typename T, typename = void>
    struct GlobalVariableStorageOf
    {
        using Type = GlobalValue<T>;
    };
    template <typename T>
    struct GlobalVariableStorageOf<T, std::enable_if_t<std::is_base_of_v<GlobalString, T>>>
    {
        using Type = T;
    };
    template <typename T>
    using GlobalVariableStorage = typename GlobalVariableStorageOf<T>::Type;

    /** @brief 전역 변수 저장소 형식(값 · 원자 값 · 범위 값)에서 등록에 쓸 주소와 범위를 꺼냅니다. */
    struct GlobalVariableUtil
    {
        /**
         * @brief 칸의 주소(`GlobalVariableInfo::_pData`)입니다. 칸 형식이 밝힌 바탕(`Storage` — 값 칸은 `GlobalValueStorage`, 글 칸은 `GlobalString`)으로 내고, 관리자가 같은 형식으로 되돌려 읽는다.
         * @details `Storage` 가 없는 형식(맨 `int32` · `bool`)은 컴파일되지 않는다.
         */
        template <typename TStorage, typename TData = typename std::remove_const_t<TStorage>::Storage>
        static auto* getData( TStorage& variable )
        {
            if constexpr ( std::is_const_v<TStorage> )
                return static_cast<const TData*>( &variable );
            else
                return static_cast<TData*>( &variable );
        }

        /** @brief `SW_GLOBAL_VARIABLE_NAME` 의 몸통입니다. @p TStorage 가 전역 변수의 칸 형식이 아니면 컴파일되지 않습니다. */
        template <typename TStorage, typename = typename std::remove_const_t<TStorage>::Storage>
        [[nodiscard]] static constexpr const utf8* getName( const utf8* pName )
        {
            return pName;
        }

        /** @brief 칸이 선언한 범위입니다. 범위 변수(`GlobalRangedValue`)만 범위가 있고 나머지는 끝이 없다. 등록이 이것으로 읽어 범위는 칸 한 곳에만 있다. */
        template <typename TStorage>
        static GlobalVariableRange getRange( const TStorage& /*variable*/ )
        {
            return GlobalVariableRange{};
        }

        template <typename T>
        static GlobalVariableRange getRange( const GlobalRangedValue<T>& variable )
        {
            return variable.getRange();
        }
    };

    /** @brief 칸 형식(`GlobalValue<T>` · `GlobalRangedValue<T>` · 글 형식)에서 값 형식(`GlobalVariableTraits` 의 키)을 얻습니다. */
    template <typename TStorage>
    struct GlobalVariableValueOf
    {
        using Type = TStorage;
    };
    template <typename T>
    struct GlobalVariableValueOf<GlobalValue<T>>
    {
        using Type = T;
    };
    template <typename T>
    struct GlobalVariableValueOf<GlobalRangedValue<T>>
    {
        using Type = T;
    };

    /**
     * @brief 전역 변수 하나의 등록 칸입니다. 정의 매크로의 등록자(`GlobalVariableAutoRegister`)와 `GlobalVariableManager::registerVariable` 이 채워 관리자에 넘긴다.
     * @details 글 칸은 가리키기만 한다. 관리자가 등록할 때 `GlobalVariableInfo` 로 복사한다.
     */
    struct GlobalVariableDesc
    {
        string_view                                _name;
        void*                                      _pData{ nullptr }; ///< `GlobalVariableUtil::getData` 가 낸 칸 주소
        std::variant<bool, int32, float32, string> _defaultValue;
        string_view                                _description;
        string_view                                _enumType;      ///< enum 변수의 리플렉션 enum 이름. 다른 타입은 빈 글
        string_view                                _moduleName;    ///< 정의한 대상의 런타임 모듈 이름(`SW_GAME_AUTO_REGISTER_MODULE`)
        GlobalVariableRange                        _range;         ///< 칸이 선언한 범위(`GlobalVariableUtil::getRange`, 범위 없는 칸은 끝이 없다)
        uint32                                     _typeSize{ 0 }; ///< enum 변수의 바이트 수. 다른 타입은 읽지 않는다
        GlobalVariableType                         _type{ GlobalVariableType::Boolean };
        bool                                       _bTestOnly{ false };

        /** @brief 칸 @p variable 에서 타입 · 주소 · 크기 · 범위를 읽어 채웁니다. @p enumType 은 enum 칸일 때만 남깁니다. */
        template <typename TStorage>
        static GlobalVariableDesc make( string_view name, TStorage& variable, std::variant<bool, int32, float32, string> defaultValue, string_view description, string_view enumType, string_view moduleName, bool bTestOnly )
        {
            using Value                           = typename GlobalVariableValueOf<TStorage>::Type;
            constexpr GlobalVariableType type     = GlobalVariableTraits<Value>::kType;
            constexpr uint32             typeSize = std::is_enum_v<Value> ? static_cast<uint32>( sizeof( Value ) ) : 0u;
            return GlobalVariableDesc{ name,
                                       GlobalVariableUtil::getData( variable ),
                                       std::move( defaultValue ),
                                       description,
                                       type == GlobalVariableType::Enum ? enumType : string_view{},
                                       moduleName,
                                       GlobalVariableUtil::getRange( variable ),
                                       typeSize,
                                       type,
                                       bTestOnly };
        }
    };

    /** @brief 전역 변수 하나의 메타데이터와 현재 값 포인터입니다. */
    struct SW_API GlobalVariableInfo
    {
        string                                     _name;
        GlobalVariableType                         _type = GlobalVariableType::Boolean;
        void*                                      _pData{ nullptr }; ///< 값 칸(`GlobalVariableUtil::getData`): 값 변수는 `GlobalValueStorage<Bits>`, 글 변수는 `GlobalString` 계열
        std::variant<bool, int32, float32, string> _defaultValue;
        string                                     _description;
        string                                     _enumType;
        string                                     _moduleName;
        uint32                                     _typeSize{ 4 };
        GlobalVariableRange                        _range{}; ///< 받는 값의 범위. 등록이 칸(`GlobalRangedValue`)에서 옮겨 적는다(범위 없는 칸은 끝이 없다)
        /**
         * @brief 테스트용(`SW_TEST_GLOBAL_VARIABLE`)이면 true 입니다.
         * @details 에디터 목록과 프리셋에서 빠집니다. 실행 인자(`-gv_*`)와 `findVariable` 은 그대로 됩니다.
         */
        bool _bTestOnly{ false };

        /**
         * @brief enum 변수의 글 값(열거자 이름)을 읽는 파서입니다. 이 변수를 등록한 `GlobalVariableManager` 의 것을 가리킵니다(매니저가 소유하고, 변수보다 오래 삽니다).
         * @details enum 이 아니거나 매니저에 등록하지 않은 변수는 nullptr 이고, 그때 `setValueFromString` 은 숫자만 받습니다.
         */
        const GlobalVariableEnumTextParser* _pEnumTextParser{ nullptr };

        /**
         * @brief 값이 바뀔 때(`setValue*` · 명령줄 · 기본값 되돌리기) 부를 콜백을 겁니다. 칸은 하나다 — 이미 걸려 있으면 단언(주인이 둘이다).
         * @details 구독이 풀리면 칸이 빈다. 변수가 먼저 사라져도(모듈 내리기 · 매니저 종료) 구독은 무효가 될 뿐 사라진 칸을 건드리지 않는다 — 예전에는 거는 쪽이
         *          `{}` 대입으로 떼다가 남이 건 것까지 지울 수 있었고, 떼는 일을 잊으면 사라진 객체를 가리켰다.
         */
        [[nodiscard]] Subscription registerValueChanged( GlobalVariableChangedDelegate delegate ) { return _onValueChanged.bind( std::move( delegate ) ); }

        /**
         * @brief *_pData 를 @p T 로 읽습니다. bool(Boolean) · int32(Int32 · Enum) · float32(Float)이고, 변수 형식이 맞지 않으면 T{} 입니다(.cpp 에서 구체화).
         * @details 글 형식은 여기 없다. 어느 형식이든 글로 바꿔 읽는 `getValueAsString`(비밀은 가린 글)을 쓴다.
         */
        template <typename T>
        T getValue() const;
        /** @brief enum 변수의 지금 값입니다(8 바이트 enum 도 자르지 않는다 — `getValue<int32>` 는 int32 로 자른다). enum 이 아니면 0 입니다. */
        [[nodiscard]] int64 getEnumValue() const;
        /**
         * @brief enum 변수의 글을 값으로 읽습니다. 값을 쓰지 않습니다. 읽지 못하면 빈 값입니다.
         * @details 열거자 이름표(`_pEnumTextParser`)를 건 뒤에는 열거자 이름과 열거자인 숫자만 받는다. 걸기 전에는 열거자인지 볼 수 없어 숫자만 받는다.
         */
        [[nodiscard]] optional<int64> tryParseEnumValue( string_view text ) const;
        /** @brief 타입에 맞게 문자열로 바꿉니다. */
        string getValueAsString() const;
        /** @brief 기본값(`_defaultValue`)을 `getValueAsString` 과 같은 형식의 글로 바꿉니다. 지금 값은 건드리지 않고 변경 콜백도 부르지 않습니다. */
        string getDefaultValueAsString() const;
        /** @brief 지금 값이 기본값과 같으면 true 입니다(편집기가 "기본으로" 단추를 바뀐 칸에만 보인다). 처리 표의 형식별 비교라 글을 짓지 않는다. */
        [[nodiscard]] bool isAtDefault() const;
        /** @brief 지금 값이 바뀌었는지 보는 해시입니다. 비밀 값은 가린 글의 해시라 바뀜을 보지 않는다. */
        [[nodiscard]] uint64 computeValueHash() const;
        /**
         * @brief 지금 값이 글 @p expected 와 같으면 true 입니다. 수 · bool 은 읽어서 견주고(실수는 @p tolerance 안), enum 은 열거자 이름으로, 글 형식은 글로 견줍니다.
         * @return @p expected 를 이 형식으로 읽지 못하거나 견줄 수 없는 값(비밀)이면 비었습니다.
         */
        [[nodiscard]] optional<bool> matchesText( string_view expected, float32 tolerance ) const;
        /** @brief 수 변수(Int32 · Float)의 지금 값입니다. 그 밖의 형식은 비었습니다. */
        [[nodiscard]] optional<float64> getNumberValue() const;
        /**
         * @brief 타입을 표시 · 프리셋용 이름으로 반환합니다(`Bool` · `Int32` · `Float` · `String`). enum 변수는 enum 타입 이름입니다.
         * @details 에디터 패널과 프리셋 저장이 같은 이름을 쓰도록 여기 한 곳에서 정합니다. 변수(`_enumType`)나 처리 테이블이 쥔 글을 가리키니 변수가 살아 있는 동안만 쓴다 — 변수 줄이 프레임마다 부르므로 사본을 짓지 않는다.
         */
        const utf8* getTypeName() const;

        /** @brief `setValue` 가 받는 값 형식입니다. bool(Boolean) · int32(Int32 · Enum) · float32(Float) · string_view(글 형식 — 경로는 받을 때 절대화)입니다. */
        template <typename T>
        static constexpr bool kIsValueType = std::is_same_v<T, bool> || std::is_same_v<T, int32> || std::is_same_v<T, float32> || std::is_same_v<T, string_view>;

        /** @brief *_pData 에 @p assignedValue 을 쓰고 변경 콜백을 부릅니다. 변수 형식이 @p T 와 맞지 않거나 범위(`_range`) 밖이면 false 이고 값은 그대로입니다. */
        template <typename T>
        bool setValue( T assignedValue )
        {
            static_assert( kIsValueType<T>, "setValue takes bool, int32, float32 or string_view" );
            if ( setValueWithoutNotify<T>( assignedValue ) == false )
                return false;
            notifyValueChanged();
            return true;
        }
        /**
         * @brief `setValue` 처럼 쓰되 변경 콜백을 부르지 않습니다(유니티 UI `SetValueWithoutNotify` 와 같은 자리).
         * @details 변경 콜백 안에서 받아들이지 못한 요청을 되돌릴 때 쓴다(콜백을 부르는 `setValue` 로 되돌리면 같은 콜백이 다시 불린다). 형식은 `kIsValueType` 넷이다(.cpp 에서 구체화).
         */
        template <typename T>
        bool setValueWithoutNotify( T assignedValue );
        /** @brief 글로 다루는 형식(`String` · `DiskPath` · `Secret`)이면 true 입니다. 값 비교 · 위젯 · 설정이 이것으로 가른다. */
        [[nodiscard]] bool isTextType() const { return _type == GlobalVariableType::String || _type == GlobalVariableType::DiskPath || _type == GlobalVariableType::Secret; }

        /** @brief 문자열을 파싱해 *_pData 에 쓰고 콜백을 부릅니다. */
        bool setValueFromString( string_view stringValue );
        /**
         * @brief 명령줄에서 받은 글을 `setValueFromString` 처럼 쓰되, enum 변수는 숫자를 오류로 거절합니다(열거자 이름만 받는다).
         * @details 숫자는 열거자를 더하거나 순서를 바꾸면 뜻이 달라진다. 에디터 · 프리셋 · 사용자 설정이 주고받는 안쪽 글은 `setValueFromString` 이라
         *          숫자를 계속 받되, 열거자가 아니거나 변수 크기에 담기지 않는 숫자는 거절한다(옛 프리셋의 숫자가 그렇게 거절되면 읽는 쪽이 경고한다).
         * @return 거절하면 이유(숫자를 줬다 · 이름 없는 열거자 · 열거자 이름표 없음 · 타입에 안 맞음 — 대상은 변수 이름 · 열거 타입 · 값 타입)입니다. 알리는 일은 부르는 쪽이 한다.
         */
        [[nodiscard]] expected<void> setValueFromCommandLine( string_view stringValue );
        /** @brief *_pData 를 _defaultValue 로 되돌립니다. */
        void resetToDefault();

    private:
        friend class GlobalVariableManager; // 잠금 밖에서 콜백을 모아 부른다(`resetAllToDefault` · `updateFromCommandLine`)

        /** @brief 걸린 변경 콜백이 있으면 부릅니다. */
        void notifyValueChanged();

    private:
        DelegateSlot<GlobalVariableChangedDelegate> _onValueChanged; ///< 값 변경 콜백 칸(`registerValueChanged`)
    };

    // 몸통은 .cpp 에 있다(처리 표 · enum 쓰기가 .cpp 안쪽이다) — 형식 넷만 구체화한다.
    // DLL 너머에서 부르므로 정의(.cpp 의 `template SW_API …`)는 내보내고 선언은 가져온다.
    extern template SW_API_EXTERN_TEMPLATE bool    GlobalVariableInfo::setValueWithoutNotify<bool>( bool );
    extern template SW_API_EXTERN_TEMPLATE bool    GlobalVariableInfo::setValueWithoutNotify<int32>( int32 );
    extern template SW_API_EXTERN_TEMPLATE bool    GlobalVariableInfo::setValueWithoutNotify<float32>( float32 );
    extern template SW_API_EXTERN_TEMPLATE bool    GlobalVariableInfo::setValueWithoutNotify<string_view>( string_view );
    extern template SW_API_EXTERN_TEMPLATE bool    GlobalVariableInfo::getValue<bool>() const;
    extern template SW_API_EXTERN_TEMPLATE int32   GlobalVariableInfo::getValue<int32>() const;
    extern template SW_API_EXTERN_TEMPLATE float32 GlobalVariableInfo::getValue<float32>() const;

    // ------------------------------------------------------------------------------
    // 2) GlobalVariableManager. 등록, 커맨드라인 동기화, 모듈 단위 해제를 맡는다.
    // ------------------------------------------------------------------------------
    /** @brief 이름에서 Info 로 가는 맵을 소유하고, 모듈을 핫 리로드할 때 그 모듈의 변수를 해제합니다. */
    class SW_API GlobalVariableManager
    {
    public:
        /** @brief 빈 맵으로 둡니다. */
        GlobalVariableManager() = default;
        /** @brief 맵만 해제합니다. 변수가 가리키는 사용자 데이터는 건드리지 않습니다. */
        virtual ~GlobalVariableManager() = default;
        /** @brief 복사를 금지합니다. */
        GlobalVariableManager( const GlobalVariableManager& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        GlobalVariableManager& operator=( const GlobalVariableManager& ) = delete;

        /** @brief 모든 변수를 기본값으로 되돌립니다. */
        void shutdown()
        {
            resetAllToDefault();
            _pCommandLine = nullptr;
        }

        /** @brief 커맨드라인 매니저에 변수들을 인자로 등록합니다. */
        void registerToCommandLine( class CommandLine* pCommandLineManager );

        /**
         * @brief 커맨드라인 인자 값으로 전역 변수들을 갱신합니다.
         * @details enum 변수는 열거자 이름만 받는다(숫자는 `applyPendingEnumText` 가 오류로 알린다). 이름은 파서가 등록된 뒤에 적용하므로
         *          그때까지 받아만 둔다. 명령줄은 리플렉션 등록보다 먼저 파싱되기 때문이다.
         */
        void updateFromCommandLine( const CommandLine* pCommandLineManager );

        /**
         * @brief enum 변수의 문자열 값(열거자 이름)을 정수로 바꾸는 파서를 등록합니다. 빈 델리게이트를 주면 해제합니다.
         * @details Core 는 리플렉션을 모르므로 enum 테이블을 가진 쪽(Engine 의 `engine::ModuleRegistrationUtil::registerGlobalVariableEnumNames`)이 등록한다. 등록하기 전에는 enum
         *          변수가 숫자만 받는다. 이 매니저의 변수에만 닿고(변수가 `_pEnumTextParser` 로 잠금 없이 읽는다), 그래서 다른 스레드가 값을 쓰지 않는
         *          기동과 종료 단계에서만 바꾼다.
         */
        void setEnumTextParser( const GlobalVariableEnumTextParser& parser );

        /**
         * @brief 명령줄에서 받아 둔 enum 변수 값(열거자 이름)을 지금 적용합니다. 파서를 건 뒤에 부릅니다.
         * @return 모르는 열거자나 숫자가 하나라도 있으면 false 입니다(오류로 알리고, 그 값은 적용하지 않습니다).
         */
        [[nodiscard]] bool applyPendingEnumText();

        /**
         * @brief 새 전역 변수를 등록합니다. 칸은 `GlobalValue<T>` · `GlobalRangedValue<T>` 나 글 형식이고, 저장 형식 · 크기 · 범위는 칸이 정한다. @p bTestOnly 는 테스트용 매크로로 선언한 변수면 true 입니다.
         * @details 맨 `int32` · `bool` 칸은 받지 않는다(컴파일 오류) — 관리자는 칸을 원자로 읽고 쓴다. enum 칸은 @p enumType 에 리플렉션 enum 이름을 준다.
         */
        template <typename TStorage>
        [[nodiscard]] bool registerVariable( string_view name, TStorage& variable, const std::variant<bool, int32, float32, string>& defaultValue, string_view description, string_view enumType = "", string_view moduleName = "", bool bTestOnly = false )
        {
            return registerStorage( GlobalVariableDesc::make( name, variable, defaultValue, description, enumType, moduleName, bTestOnly ) );
        }

        /**
         * @brief pHead 로 시작하는 연결 리스트의 변수를 등록합니다. 변수마다 등록자에 찍힌 모듈 이름(`GlobalVariableDesc::_moduleName`)으로 오른다.
         * @details 올리는 쪽의 이름과 맞는지는 모듈을 올리는 길(`engine::ModuleRegistrationUtil::verifyModuleAutoRegisterNames`)이 먼저 본다 — 호스트 이미지(Engine · App · 배포의 정적 링크)는 여러 대상의 등록자를 함께 올린다.
         */
        void registerPendingVariables( const struct GlobalVariableAutoRegister* pHead );

        /**
         * @brief 특정 모듈 이름으로 등록된 변수들을 해제합니다.
         * @details 방송(`updateFromCommandLine` · `resetAllToDefault`) 중에 부르면 단언한다. 방송은 잠금을 놓고 정보 포인터로 값을 쓰고 콜백을 부르므로,
         *          그 사이에 지우면 해제된 칸을 쓴다. 모듈 내리기는 방송과 같은 스레드에서, 방송이 끝난 뒤에 한다.
         */
        void unregisterVariablesByModule( string_view moduleName );

        /** @brief 문자열을 파싱해 변수 값을 설정합니다. */
        bool setValueFromString( string_view name, string_view stringValue );
        /**
         * @brief 디스크 경로 변수(`GlobalDiskPath`)의 상대 경로 기준을 정합니다. 기동 때 한 번 - 명령줄을 읽는 쪽(`CommandLineSubsystem`)이 그 셸의 작업 폴더로 부른다.
         * @details 정하기 전에는 상대 경로 값을 거절한다(절대 경로 · 빈 값은 받는다).
         */
        static void setPathBaseFolder( const AbsolutePath& baseFolder );

        /** @brief 특정 변수를 기본값으로 되돌립니다. */
        bool resetToDefault( string_view name );

        /** @brief 모든 변수를 기본값으로 되돌립니다. */
        void resetAllToDefault();

        /**
         * @brief 이름으로 전역 변수 정보를 찾습니다.
         * @details 반환한 포인터는 그 변수가 등록 해제될 때까지 유효합니다. 다른 변수를 등록하거나 해제해도 옮겨지지
         *          않습니다. 그래서 패널처럼 "이름을 훑으며 포인터를 모아 두었다가 한 번에 그리는" 방식이 안전합니다.
         * @note 이 보장은 맵이 주는 것이 아닙니다. `sw::unordered_map` 은 밀집 배열이라 삽입하면 재할당으로
         *       모든 원소가, 삭제하면 swap-and-pop 으로 마지막 원소가 옮겨 갑니다. 그래서 값을 `unique_ptr` 로 보관합니다.
         *       맵이 흔들려도 가리키는 객체는 제자리에 있습니다(값으로 담고 그 주소를 내주면 안 됩니다).
         */
        GlobalVariableInfo* findVariable( string_view name );
        /**
         * @brief 변수 객체(정의 매크로의 C++ 변수 — 다른 TU 는 `SW_EXTERN_GLOBAL_VARIABLE`)로 정보를 찾습니다. 등록하지 않았으면 nullptr 입니다.
         * @details 코드가 자기 변수를 구독할 때 이름 글자 대신 쓴다 — 철자가 틀리면 실행이 아니라 컴파일에서 멈춘다. 포인터 수명은 이름 조회와 같다.
         *          이름이 `findVariable` 과 다른 까닭: 같은 이름의 템플릿이면 문자열 리터럴 호출(`findVariable( "gv_x" )`)을 템플릿이 가져간다.
         */
        template <typename T>
        GlobalVariableInfo* findVariableOf( const T& variable )
        {
            return findVariableByStorage( GlobalVariableUtil::getData( variable ) );
        }

        /**
         * @brief 등록된 변수의 포인터를 @p outVariables 에 채웁니다(먼저 비운다, 순서 없음, 스레드 안전).
         * @details 포인터는 `findVariable` 과 같이 그 변수가 해제될 때까지 유효합니다. 들고 있는 쪽은 `getRegistrationGeneration` 이 바뀌면 다시 채웁니다.
         */
        void collectVariables( vector<GlobalVariableInfo*>& outVariables ) const;

        /**
         * @brief 등록 세대입니다. 변수를 등록하거나 해제(모듈 언로드)할 때마다 오릅니다.
         * @details 목록을 캐시하는 쪽(전역 변수 패널)이 이것만 비교해 매 프레임 이름을 복사하지 않는다. 값 변경으로는 오르지 않는다.
         */
        uint64 getRegistrationGeneration() const { return _registrationGeneration.load( std::memory_order_acquire ); }

    private:
        /** @brief 등록 칸 하나를 등록합니다(`registerVariable` · `registerPendingVariables`). 글 칸은 여기서 `GlobalVariableInfo` 로 복사한다. */
        [[nodiscard]] bool registerStorage( const GlobalVariableDesc& desc );
        /** @brief `collectVariables` 의 몸통입니다. 잠금은 부른 쪽이 쥐었다(`registerToCommandLine` 은 명령줄 포인터를 함께 바꾸려고 배타 잠금을 쥔다). */
        void collectVariablesLocked( vector<GlobalVariableInfo*>& outVariables ) const SW_REQUIRES_SHARED_LOCK( _mutex );
        /** @brief 값 칸 주소(`GlobalVariableInfo::_pData`)로 찾습니다. 템플릿 `findVariableOf( variable )` 이 부릅니다. */
        GlobalVariableInfo* findVariableByStorage( const void* pData );

    private:
        mutable shared_mutex _mutex;
        /**
         * @brief 이름 → 변수 맵입니다. 값이 `unique_ptr` 인 이유는 주소 안정성입니다(`findVariable` 참고).
         */
        unordered_map<string, unique_ptr<GlobalVariableInfo>> _variableMap SW_GUARDED_BY( _mutex );
        /** @brief `_variableMap` 에 넣거나 뺄 때마다 오른다(`getRegistrationGeneration`). 쓰기는 배타 잠금 안에서만 한다. */
        atomic<uint64> _registrationGeneration{ 1 };
        /**
         * @brief `registerToCommandLine` 이 넘겨준 파서입니다. 나중에 등록되는 변수의 보류값을 여기서 꺼냅니다.
         * @details 소유하지 않습니다. 둘 다 `Engine` 이 들고 있고, 선언 순서상 이 매니저가 먼저 파괴됩니다. 모듈은
         *          `CommandLine` 을 서비스로 받을 수 없으므로(HostOnly) 보류값을 꺼내는 경로는 이 포인터뿐입니다.
         */
        class CommandLine* _pCommandLine{ nullptr };
        /** @brief 명령줄에서 글로 받아 파서를 기다리는 enum 변수 값입니다(이름 → 글). `applyPendingEnumText` 가 비웁니다. */
        unordered_map<string, string> _pendingEnumTextMap SW_GUARDED_BY( _mutex );
        /**
         * @brief enum 변수의 글 값 파서입니다(`setEnumTextParser`). 등록한 enum 변수가 이 주소를 가리키므로 매니저는 옮겨지지 않습니다(복사 금지).
         * @details 잠금으로 지키지 않는다. 변수가 포인터(`_pEnumTextParser`)로 잠금 없이 읽으므로, 바꾸는 일은 다른 스레드가 값을 쓰지 않는 기동 · 종료 단계로 한정한다.
         */
        GlobalVariableEnumTextParser _enumTextParser;
        /** @brief 잠금을 놓고 변수 정보 포인터를 쓰는 방송(`updateFromCommandLine` · `resetAllToDefault`) 수입니다. 0 이 아닐 때 등록 해제는 단언한다. */
        atomic<uint32> _broadcastCount{ 0 };

        SW_SUBSYSTEM_SLOT( GlobalVariableManager, Required, GameVisible );
    };

    // ------------------------------------------------------------------------------
    // 3) GlobalVariableAutoRegister. 정적 초기화 때 하나뿐인 전역 리스트에 연결된다(타입 등록자와 같다).
    // ------------------------------------------------------------------------------
    /**
     * @brief 정적 객체가 전역 사슬(`getChain()`)에 자신을 붙입니다. 어느 이미지(Engine, 모듈, App, 테스트)에서 정의해도 같습니다.
     * @details 등록자는 자기 모듈 이름을 안다 — 정의 매크로가 CMake 가 대상마다 준 `SW_GAME_AUTO_REGISTER_MODULE`(리플렉션 `--module` 과 같은 값)을 찍는다.
     *          정의가 없는 대상에서 매크로를 쓰면 컴파일 오류다(폴백 없음). 언리얼은 UBT 가 대상마다 `UE_MODULE_NAME` 을 정의한다.
     *          - 호스트 이미지(Engine · App · Server · DevTools, 배포본의 모든 것): 기동할 때 `CommandLineSubsystem` 이 걷어 등록자의 이름으로 올린다.
     *          - 동적 모듈(EditorModule, SWGame, 키트 …): 로드 직후 올리는 쪽이 타입 등록자와 함께 걷어 등록하고(`engine::ModuleRegistrationUtil::registerModuleTypes`),
     *            등록자 이름이 올리는 쪽 이름과 다르면 오류로 멈춘다(남의 이름으로 들어가면 그 모듈을 내릴 때 해제되지 않는다).
     *            언로드하기 전에 그 이름으로 해제한다(`engine::ModuleRegistrationUtil::unregisterModuleTypes`). 모듈 코드는 등록과 해제를 부르지 않는다.
     *          주의: 헤더 매크로로 모듈 로컬 헤드를 바꿔 끼우는 방식은 그 헤더를 include 하지 않은 .cpp 의 변수를 조용히 Engine 리스트에
     *          붙여, 모듈이 언로드된 뒤 매니저가 언맵된 주소를 가리키게 한다.
     */
    struct SW_API GlobalVariableAutoRegister
    {
        // 글 칸은 복사하지 않고 가리킨다 — 정의 매크로의 문자열 리터럴이라 등록자와 같은 이미지에 정적 수명으로 있다. 복사하면 등록자마다
        // 정적 초기화 때(메모리 프로파일러가 서기 전) sw 블록이 잡혀, 태그에 실리지 않는 기동 상주량(Debug 수백 개 · 수십 KB)이 된다.
        GlobalVariableDesc          _desc;
        GlobalVariableAutoRegister* _pNext;

        /** @brief `getChain()` 사슬의 앞에 연결합니다. @p desc 의 글 칸은 등록자보다 오래 사는 정적 글을 가리켜야 합니다. */
        explicit GlobalVariableAutoRegister( GlobalVariableDesc desc ) noexcept; // 정적 초기화 계약: 사슬에 다는 일뿐이고 던질 길은 기본값 글의 메모리 부족뿐이다(`StaticAutoRegisterSite`)

        /**
         * @brief 정의 매크로가 부르는 오버로드입니다. 저장 타입과 크기는 칸이, 기본값은 지금 @p variable 의 값이 정합니다(`GlobalVariableDesc::make`).
         * @details 매크로가 변수를 기본값으로 초기화한 바로 다음 줄에서 만들어지므로(같은 TU 의 정적 초기화는 선언 순서다) 읽는 값이 곧 기본값이다.
         *          @p pTypeName 은 매크로 첫 인자의 문자열(`#type`)이고 enum 일 때만 남긴다. 에디터와 명령줄이 그 이름으로 리플렉션 enum 테이블을 찾는다.
         *          @p pModuleName 은 매크로가 넘기는 `SW_GAME_AUTO_REGISTER_MODULE` 이다.
         */
        template <typename TStorage>
        GlobalVariableAutoRegister( const utf8* pName, TStorage& variable, const utf8* pTypeName, const utf8* pDescription, const utf8* pModuleName, bool bTestOnly ) noexcept
            : GlobalVariableAutoRegister( GlobalVariableDesc::make( pName, variable, readDefault( variable ), pDescription, pTypeName, pModuleName, bTestOnly ) )
        {
        }

        /** @brief 아직 아무도 가져가지 않은 등록자들의 리스트 헤드입니다(Engine.dll 이 가집니다). 가져가서 등록한 쪽이 nullptr 로 비웁니다. */
        static RegistrationChain<GlobalVariableAutoRegister>& getChain();

    private:
        /** @brief 정의 매크로가 막 초기화한 @p variable 의 값을 기본값 저장 타입으로 읽습니다. 글 변수는 `get` 으로만 읽힌다. */
        template <typename TStorage>
        static typename GlobalVariableTraits<typename GlobalVariableValueOf<TStorage>::Type>::StorageType readDefault( const TStorage& variable )
        {
            using Value = typename GlobalVariableValueOf<TStorage>::Type;
            if constexpr ( std::is_base_of_v<GlobalString, TStorage> )
                return static_cast<const GlobalString&>( variable ).get(); // 비밀 변수도 기본값은 정의 매크로의 글자 상수라 비밀이 아니다
            else
                return static_cast<typename GlobalVariableTraits<Value>::StorageType>( static_cast<Value>( variable ) );
        }
    };

} // namespace sw

// ------------------------------------------------------------------------------
// 4) 정의와 참조 매크로. 첫 인자가 타입이고, 종류는 매크로 이름이 정한다.
// ------------------------------------------------------------------------------
// `SW_GLOBAL_VARIABLE`              일반: 에디터 목록 · 프리셋 · 실행 인자 모두에 나온다. 런타임에 바꿔 볼 설정(`gv_viewMode` …). `Dev/` 소스에서는 컴파일 오류다.
// `SW_TEST_GLOBAL_VARIABLE`         테스트용: 벤치 · 자동화 · 진단 스위치. 에디터 목록 · 프리셋에서 빠지고(`_bTestOnly`), **Shipping 에서는
//                                   등록되지 않아** 기본값으로만 읽힌다(실행 인자로도 에디터로도 못 바꾼다).
// `SW_EXTERN_GLOBAL_VARIABLE`       다른 TU 에서 참조한다. 종류와 상관없이 같다. 타입이 정의와 어긋나면 안 된다.
// `SW_GLOBAL_VARIABLE_RANGE`        범위가 있는 int32 · float32(`GlobalRangedValue`). 참조는 `SW_EXTERN_GLOBAL_VARIABLE_RANGE`, 쓰기는 `trySet` 하나다.
// `SW_GLOBAL_VARIABLE_NAME`         변수의 등록 이름 글이다(명령줄 인자 · 콘솔 줄을 지을 때). 이름을 리터럴로 다시 적지 않는다.
//
//     SW_GLOBAL_VARIABLE( int32, gv_viewMode, 0, "…" );
//     SW_GLOBAL_VARIABLE( RHIBackend, gv_rhiBackend, RHIBackend::DirectX12, "…" );   // enum — `#type` 이 리플렉션 enum 이름이다
//     SW_TEST_GLOBAL_VARIABLE( int32, gv_stressTestMeshes, 0, "…" );
//     SW_GLOBAL_VARIABLE( GlobalString, gv_<이름>, "", "…" );                            // 읽기는 `gv_<이름>.get()`
//     SW_EXTERN_GLOBAL_VARIABLE( int32, gv_viewMode );
//
// 타입은 `bool`, `int32`, `float32`, `GlobalString`(글 — `get` 사본으로만 읽는다), `GlobalDiskPath`, enum 이다(`GlobalVariableTraits`). 에셋 참조는 `GlobalAssetPath`(Engine, 읽기는 `getPath`)다. 글이 아닌 타입은 `GlobalValue<type>`(원자 칸)으로
// 선언된다(`GlobalVariableStorage`) — 다른 스레드가 쓰는 맨 변수가 생기지 않는다. enum 은 리플렉션에 등록된 이름 그대로 적는다
// (`#type` 이 그 문자열이 된다. `sw::RHIBackend` 처럼 한정하면 찾지 못한다). 기본값은 변수 초기화에만 쓰고, 등록자는 그 변수에서 읽는다.
// 종류 · 모드를 고르는 설정은 숫자 코드(`int32` 0 · 1 · 2)로 두지 않고 enum 으로 둔다: 명령줄은 열거자 이름(`-gv_rhiBackend=Vulkan`)만 받고 숫자는 오류다.
// 테스트용 변수는 바꿀 길이 없는 구성에서 `const` 상수다 — 등록만 빼고 보통 변수로 두면 그 변수를 읽는 개발 분기(프로파일 · 디버그 보기 · 흉내 · 스트레스 장면)가
// 배포 바이너리에 그대로 실려 나갔다(Release 와 Shipping 은 다른 구성이다 — 테스트 장치는 Shipping 에 없어야 한다). 상수면 컴파일러 · 링크 시간 최적화가 분기를 접어 지운다.
// 테스트 장치(스크린샷 · 프로파일 프레임 · 자동 플레이 · 결정적 실행)는 Release(개발 구성)까지만 있다 — 배포 실행 파일을 스크립트가 조종하는 길을 두지 않는다
// 배포본에서도 바꿔야 하는 값은 테스트용이 아니라 일반 변수(`SW_GLOBAL_VARIABLE`)다.
// 다른 TU 에서 읽는 테스트용 변수는 `SW_EXTERN_TEST_GLOBAL_VARIABLE` 로 참조한다 — 정의와 `const` 여부가 같아야 링크된다(일반 참조로 적으면 Shipping 링크가 멈춘다).
// 상수가 된 변수에 값을 쓰는 코드는 Shipping 에서 컴파일 오류다 — 개발 분기에서만 쓰게 한다.
//
// 정의 매크로는 대상의 `SW_GAME_AUTO_REGISTER_MODULE`(CMake 가 준다)을 등록자에 찍는다 — 정의가 없는 대상에서 쓰면 컴파일 오류다.
// `name` 은 선언자 이름이면서 `#name`(문자열화)과 `sw_reg_##name`(토큰 붙이기)으로도 쓰이고, `type` 은 선언 타입이면서 `#type` 이다.

// 일반 · 테스트용 정의가 함께 펼치는 몸통이다. 등록자의 테스트용 표시(`bTestOnly`)만 다르다.
#define SW_GLOBAL_VARIABLE_INTERNAL( type, name, defaultValue, desc, bTestOnly ) \
    extern ::sw::GlobalVariableStorage<type> name;                               \
    ::sw::GlobalVariableStorage<type>        name = ( defaultValue );            \
    static ::sw::GlobalVariableAutoRegister  sw_reg_##name( #name, name, #type, desc, SW_GAME_AUTO_REGISTER_MODULE, bTestOnly )

// 일반 정의는 `Dev/` 소스(`SourcePathUtil::isDevFolderSourcePath`)에 두지 않는다. 배포가 짓지 않는 개발 도구의 스위치는 테스트용이다(에디터 전역 변수 창 · 프리셋에서 빠진다).
#define SW_GLOBAL_VARIABLE_PATH_CHECK( pMacroName ) \
    static_assert( ::sw::SourcePathUtil::isDevFolderSourcePath( ::sw::source_location::current().file_name() ) == false, pMacroName " 를 Dev/ 소스에 쓸 수 없다 - 개발 도구의 스위치는 SW_TEST_GLOBAL_VARIABLE 로 정의한다" )

/** @brief 전역 변수를 정의하고 등록 리스트에 매답니다: `( type, name, defaultValue, desc )`. `Dev/` 소스에서는 컴파일되지 않는다(`SW_TEST_GLOBAL_VARIABLE` 을 쓴다). */
#define SW_GLOBAL_VARIABLE( type, name, defaultValue, desc ) \
    SW_GLOBAL_VARIABLE_PATH_CHECK( "SW_GLOBAL_VARIABLE" );   \
    SW_GLOBAL_VARIABLE_INTERNAL( type, name, defaultValue, desc, false )

// 범위 정의의 컴파일 검사다. 기본값이 범위 안이어야 Shipping 의 테스트용 상수도 범위 안이다.
#define SW_GLOBAL_VARIABLE_RANGE_CHECK( type, name, defaultValue, minValue, maxValue )                                                                     \
    static_assert( std::is_same_v<type, ::int32> || std::is_same_v<type, ::float32>, #name ": a range is declared only for int32 and float32 variables" ); \
    static_assert( ( minValue ) <= ( defaultValue ) && ( defaultValue ) <= ( maxValue ), #name ": the default value is outside the declared range" )

#define SW_GLOBAL_VARIABLE_RANGE_INTERNAL( type, name, defaultValue, desc, minValue, maxValue, bTestOnly )                                                                 \
    SW_GLOBAL_VARIABLE_RANGE_CHECK( type, name, defaultValue, minValue, maxValue );                                                                                        \
    extern ::sw::GlobalRangedValue<type>    name;                                                                                                                          \
    ::sw::GlobalRangedValue<type>           name( ( defaultValue ), ::sw::GlobalVariableRange{ static_cast<::float64>( minValue ), static_cast<::float64>( maxValue ) } ); \
    static ::sw::GlobalVariableAutoRegister sw_reg_##name( #name, name, #type, desc, SW_GAME_AUTO_REGISTER_MODULE, bTestOnly )

/**
 * @brief 받는 값의 범위(양 끝 포함)가 있는 int32 · float32 전역 변수를 정의합니다: `( type, name, defaultValue, desc, minValue, maxValue )`.
 * @details 값을 받는 입구가 범위 밖 값을 거절하므로(`GlobalVariableRange`) 읽는 쪽은 `MathUtil::clamp` · `max` 로 다시 자르지 않는다. 끝이 없는 쪽은 `MathUtil::kMaxInt32` 를 적는다.
 *          변수 형식은 `GlobalRangedValue<type>` 이라 코드는 대입하지 못하고 `trySet` 으로 쓴다. 다른 TU 는 `SW_EXTERN_GLOBAL_VARIABLE_RANGE` 로 참조한다.
 *          앞 네 인자의 차례는 `SW_GLOBAL_VARIABLE` 과 같다(실행 인자 도구 `Tools/launch-args` 가 같은 자리에서 읽는다).
 */
#define SW_GLOBAL_VARIABLE_RANGE( type, name, defaultValue, desc, minValue, maxValue ) \
    SW_GLOBAL_VARIABLE_PATH_CHECK( "SW_GLOBAL_VARIABLE_RANGE" );                       \
    SW_GLOBAL_VARIABLE_RANGE_INTERNAL( type, name, defaultValue, desc, minValue, maxValue, false )

/**
 * @brief 테스트용 전역 변수입니다. 개발 구성(Debug · Release)에서 등록되고, Shipping 에서는 상수입니다(등록도 없고 바꿀 길도 없다): `( type, name, defaultValue, desc )`.
 * @details 정의 · 참조한 파일은 개발 전용 자리여야 한다(`SW_DEV_REGISTRATION_PATH_CHECK`). 런타임 코드는 일반 창구
 *          (`RenderDiagnostics` · `DeterministicRunSubsystem` · 프레임 관찰자 · 렌더 리스너 · 개발 부분 등록)만 두고 개발 쪽이 스스로 붙는다.
 */
#if defined( SW_SHIPPING )
    #define SW_TEST_GLOBAL_VARIABLE( type, name, defaultValue, desc ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_TEST_GLOBAL_VARIABLE" );  \
        extern const type name;                                       \
        const type        name = ( defaultValue )
    #define SW_EXTERN_TEST_GLOBAL_VARIABLE( type, name )                    \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_EXTERN_TEST_GLOBAL_VARIABLE" ); \
        extern const type name
    #define SW_TEST_GLOBAL_VARIABLE_RANGE( type, name, defaultValue, desc, minValue, maxValue ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_TEST_GLOBAL_VARIABLE_RANGE" );                      \
        SW_GLOBAL_VARIABLE_RANGE_CHECK( type, name, defaultValue, minValue, maxValue );         \
        extern const type name;                                                                 \
        const type        name = ( defaultValue )
    #define SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE( type, name )                    \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE" ); \
        extern const type name
#else
    #define SW_TEST_GLOBAL_VARIABLE( type, name, defaultValue, desc ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_TEST_GLOBAL_VARIABLE" );  \
        SW_GLOBAL_VARIABLE_INTERNAL( type, name, defaultValue, desc, true )
    #define SW_EXTERN_TEST_GLOBAL_VARIABLE( type, name )                    \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_EXTERN_TEST_GLOBAL_VARIABLE" ); \
        extern ::sw::GlobalVariableStorage<type> name
    /** @brief 범위가 있는 테스트용 전역 변수입니다: `( type, name, defaultValue, desc, minValue, maxValue )`. Shipping 에서는 기본값 상수다(기본값이 범위 안인지는 컴파일이 본다). */
    #define SW_TEST_GLOBAL_VARIABLE_RANGE( type, name, defaultValue, desc, minValue, maxValue ) \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_TEST_GLOBAL_VARIABLE_RANGE" );                      \
        SW_GLOBAL_VARIABLE_RANGE_INTERNAL( type, name, defaultValue, desc, minValue, maxValue, true )
    /** @brief 다른 TU 에서 범위가 있는 테스트용 전역 변수(`SW_TEST_GLOBAL_VARIABLE_RANGE`)를 참조합니다: `( type, name )`. Shipping 에서는 상수 참조다. */
    #define SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE( type, name )                    \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE" ); \
        extern ::sw::GlobalRangedValue<type> name
#endif

/**
 * @brief 전역 변수의 등록 이름(`"gv_…"`)입니다: `( variable )`. 명령줄 인자 · 콘솔 줄처럼 이름 글이 필요한 자리에서 리터럴 대신 씁니다.
 * @details 변수의 선언이 보이지 않거나 이름이 바뀌면 컴파일이 멈춘다. `decltype` 만 보므로 변수를 링크하지 않는다. 값이나 정보가 필요하면 변수를 직접 읽거나
 *          `findVariableOf` 로 찾는다. 이름공간을 붙인 이름(`sw::gv_x`)은 넘기지 않는다 — 적은 글이 그대로 이름이 된다.
 */
#define SW_GLOBAL_VARIABLE_NAME( variable ) ::sw::GlobalVariableUtil::getName<decltype( variable )>( #variable )

/** @brief 다른 TU 에서 일반 전역 변수(`SW_GLOBAL_VARIABLE`)를 참조합니다: `( type, name )`. 테스트용 변수는 `SW_EXTERN_TEST_GLOBAL_VARIABLE` 로 참조합니다. */
#define SW_EXTERN_GLOBAL_VARIABLE( type, name ) extern ::sw::GlobalVariableStorage<type> name
/**
 * @brief 다른 TU 에서 범위가 있는 전역 변수(`SW_GLOBAL_VARIABLE_RANGE`)를 참조합니다: `( type, name )`. 정의와 형식(`GlobalRangedValue`)이 같아야 한다.
 * @details 일반 참조로 적으면 MSVC 는 링크에서 멈추지만(변수 이름에 형식이 든다) Itanium ABI(Linux · Android)는 이름에 형식이 없어 조용히 어긋난다. 정의 TU 가 같은 헤더를 보면 컴파일이 잡는다.
 */
#define SW_EXTERN_GLOBAL_VARIABLE_RANGE( type, name ) extern ::sw::GlobalRangedValue<type> name
