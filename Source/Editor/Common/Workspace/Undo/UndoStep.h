/**
 * @file Editor/Common/Workspace/Undo/UndoStep.h
 * @brief 되돌리기 · 다시 하기 단계 하나입니다 — 데이터(부를 함수의 이름 해시 + 인자 바이트)라 편집기 모듈을 리로드해도 기록이 넘어간다.
 * @details 언리얼 `FTransaction` 이 오브젝트 상태를 직렬화해 기록하듯, 단계는 코드가 아니라 값이다. 실행은 이름 해시로 처리기 표(`UndoStepRegistry`)에서
 *          함수를 찾아 인자를 읽어 부른다. 함수는 처음 쓰일 때 저절로 표에 오르고(`UndoStepFunction<&F>`), 그 함수가 든 DLL 이 내려가면 빠진다 —
 *          새 DLL 이 올라오면 같은 이름으로 다시 오른다. 이름은 함수의 정규 이름(시그니처 문자열)이라 함수 이름 · 인자 형을 바꾸면 옛 기록의 그 단계는
 *          찾지 못해 건너뛴다(로그).
 *
 *          패널 인스턴스에 묶인 대상(미리보기 창의 위젯 · 열린 문서 버퍼)은 리로드 뒤에 없으므로 코드 단계(`_transient`)를 허용한다. 코드 단계는 그것을 만든
 *          패널의 소유자(`UndoStepOwner`)에 묶여, 소유자가 사라지면(패널을 닫거나 그 확장 DLL 이 내려가면) 모든 스택에서 빠진다. 기록을 맡길 때도 버린다(`CommandStack::save`).
 *
 *          인자 형: 산술 · 열거형 · 단순 복사 구조체(바이트 그대로), `string`, 그 둘의 `vector`. 그 밖의 형은 같은 이름의 `writeUndoArgument` · `readUndoArgument`
 *          겹지정을 그 형 옆에 둔다(`ObjectSnapshot`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Serialization/Serializer/Archive.h"

#include <tuple>
#include <type_traits>

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    /** @brief 단순 복사 형(산술 · 열거형 · 단순 구조체)을 바이트 그대로 씁니다. */
    template <typename T, std::enable_if_t<std::is_trivially_copyable_v<T>, int> = 0>
    void writeUndoArgument( Archive& archive, const T& value )
    {
        archive.writeBytes( &value, sizeof( T ) );
    }
    /** @brief 단순 복사 형을 읽습니다. */
    template <typename T, std::enable_if_t<std::is_trivially_copyable_v<T>, int> = 0>
    [[nodiscard]] bool readUndoArgument( Archive& archive, T& outValue )
    {
        return archive.readBytes( &outValue, sizeof( T ) );
    }
    /** @brief 글을 씁니다. */
    inline void writeUndoArgument( Archive& archive, const string& value )
    {
        archive.writeString( value );
    }
    /** @brief 글을 읽습니다. */
    [[nodiscard]] inline bool readUndoArgument( Archive& archive, string& outValue )
    {
        auto loadedValue = archive.readString();
        if ( archive.isError() )
            return false;
        outValue = std::move( loadedValue );
        return true;
    }
    /** @brief 목록을 씁니다(개수 + 원소). 개수는 `Archive::readCount` 가 읽는 uint32 다. */
    template <typename T>
    void writeUndoArgument( Archive& archive, const vector<T>& listValue )
    {
        SW_ASSERT( listValue.size() <= std::numeric_limits<uint32>::max() );
        archive << static_cast<uint32>( listValue.size() );
        if constexpr ( std::is_trivially_copyable_v<T> )
        {
            if ( listValue.empty() == false )
                archive.writeBytes( listValue.data(), listValue.size() * sizeof( T ) );
        }
        else
        {
            for ( const T& value : listValue )
            {
                writeUndoArgument( archive, value );
            }
        }
    }
    /**
     * @brief 목록을 읽습니다. 개수가 남은 바이트로 담을 수 없으면 늘리지 않고 false 입니다(@p outListValue 그대로).
     * @details 기록 바이트는 모듈 리로드 · 상태 표를 거쳐 오므로 깨진 개수로 먼저 크기를 잡으면 거대한 할당이 난다(`readCount` 가 원소 최소 바이트로 견준다).
     */
    template <typename T>
    [[nodiscard]] bool readUndoArgument( Archive& archive, vector<T>& outListValue )
    {
        constexpr uint32 kMinBytesPerElement = std::is_trivially_copyable_v<T> ? static_cast<uint32>( sizeof( T ) ) : 1u;
        const uint32     count               = archive.readCount( kMinBytesPerElement );
        if ( archive.isError() )
            return false;
        outListValue.resize( static_cast<size_t>( count ) );
        if constexpr ( std::is_trivially_copyable_v<T> )
        {
            return count == 0 || archive.readBytes( outListValue.data(), count * sizeof( T ) );
        }
        else
        {
            for ( T& value : outListValue )
            {
                if ( readUndoArgument( archive, value ) == false )
                    return false;
            }
            return true;
        }
    }

    /**
     * @class UndoAssetRef
     * @brief 되돌리기 단계 인자의 에셋 참조입니다. 만들 때 경로의 정체성(GUID)을 적고, 실행할 때 지금 경로로 풉니다.
     * @details 단계 인자에 경로 글을 두면 에셋을 옮긴 뒤 Ctrl+Z 가 옛 자리를 가리켜 프리팹 연결이 끊기거나 파일을 옛 자리에 되살린다.
     *          유니티 Undo 가 에셋을 GUID 로 적는 방식이다. 색인에 없는 경로(정체성 없는 파일)는 경로 글 그대로 든다(`AssetIndex::makeIndexedReferenceText`).
     */
    class SW_EDITOR_API UndoAssetRef final
    {
    public:
        UndoAssetRef() = default;
        /** @brief 에셋 id @p assetID 를 지금 색인의 정체성으로 적습니다. 빈 글이면 "가리키지 않음" 입니다. */
        [[nodiscard]] static UndoAssetRef capture( string_view assetID );
        /**
         * @brief 지금 에셋 id 입니다. "가리키지 않음" 이면 빈 글입니다.
         * @return GUID 가 색인에 없으면(그 에셋을 지웠다) 경고 로그를 남기고 없음입니다. 옛 경로로 대신하지 않는다.
         */
        [[nodiscard]] optional<string> resolve() const;
        /** @brief 적힌 참조 글(`guid:<32자>` 또는 경로 글)입니다. 로그 · 테스트용입니다. */
        const string& getText() const { return _text; }

    private:
        friend void writeUndoArgument( Archive& archive, const UndoAssetRef& value );
        friend bool readUndoArgument( Archive& archive, UndoAssetRef& outValue );

    private:
        string _text; ///< 참조 글
    };
    /** @brief 에셋 참조를 씁니다(참조 글). */
    inline void writeUndoArgument( Archive& archive, const UndoAssetRef& value )
    {
        archive.writeString( value._text );
    }
    /** @brief 에셋 참조를 읽습니다. */
    [[nodiscard]] inline bool readUndoArgument( Archive& archive, UndoAssetRef& outValue )
    {
        return readUndoArgument( archive, outValue._text );
    }
} // namespace sw::editor

namespace sw::editor
{
    /** @brief 인자 바이트를 읽어 함수 하나를 부르는 처리기입니다. 인자를 다 읽지 못하면 false 입니다. */
    /**
     * @struct UndoStepContext
     * @brief 단계를 실행하는 문맥 — 지금 그 단계를 되돌리거나 다시 하는 스택입니다. 데이터 단계 처리기가 첫 인자로 `UndoStepContext&` 를 받으면 틀이 넘긴다.
     * @details 처리기가 "어느 스택이 나를 부르는가" 를 전역(실행 중 스택 칸)에서 찾지 않게 한다. 문맥이 필요 없는 처리기는 받지 않는다(서명이 그대로다).
     */
    struct UndoStepContext
    {
        ::sw::CommandStack& _stack;
    };

    using UndoStepInvoker = bool ( * )( Archive& arguments, UndoStepContext& context );

    /** @struct UndoStepHandler @brief 처리기 한 줄 — 함수 이름 해시와 부르는 함수입니다. 등록자(`UndoStepRegistrar`)가 들고 그 주소가 목록에 오른다. */
    struct UndoStepHandler
    {
        uint64          _functionHash; ///< 처리기 이름 해시
        UndoStepInvoker _invoker;      ///< 인자를 읽어 함수를 부른다
    };

    /**
     * @class UndoStepRegistry
     * @brief 이름 해시 → 처리기 목록입니다. `UndoStepFunction` 의 등록자만 고친다(정적 초기화 · DLL 언로드). 목록은 공용 정적 등록 목록(`RegistrationList`)이다.
     * @details 같은 해시를 여러 DLL 이 올릴 수 있다(편집기 확장이 같은 헤더 함수를 쓸 때) — 줄은 이름 없이 올려 둘 다 남기고, 찾기는 먼저 오른 줄을 준다.
     *          한 DLL 이 내려가 그 줄이 빠져도 다른 DLL 의 같은 줄이 남는다(예전의 "올린 곳 수" 세기를 줄마다 하나로).
     */
    class SW_EDITOR_API UndoStepRegistry
    {
    public:
        /** @brief 처리기 줄을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 구독이 풀리면 내린다. 빈 줄이면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( const UndoStepHandler* pHandler );
        /** @brief 처리기입니다. 없으면 nullptr 입니다. */
        static UndoStepInvoker find( uint64 functionHash );
    };

    /** @brief `UndoStepFunction` 이 두는 정적 등록자입니다. 처리기 줄을 들고, 만들 때 올리고 사라질 때(그 DLL 이 내려갈 때) 내립니다(공통 틀 `StaticRegistrar`). */
    struct UndoStepRegistrar
    {
        /** @param site 처리기를 둔 자리입니다. 등록자가 `UndoStepFunction` 템플릿의 정적 멤버라 기본값은 이 헤더의 그 줄이고, 겹친 처리기는 로그의 함수 해시로 가른다 */
        UndoStepRegistrar( uint64 functionHash, UndoStepInvoker invoker, SourceLocation site = SourceLocation::current() )
            : _handler{ functionHash, invoker }
            , _registrar{ &_handler, &UndoStepRegistry::subscribe, site }
        {
        }

    private:
        UndoStepHandler                         _handler;   ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticRegistrar<const UndoStepHandler*> _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };

    /**
     * @class UndoStepOwner
     * @brief 코드 단계의 주인입니다. 패널이 멤버로 들고, 사라질 때 알린다 — 그 주인의 코드 단계를 받은 스택이 구독해 그 명령을 뺀다(`CommandStack::removeOwnedBy`).
     * @details 살아 있는 스택의 전역 목록을 두지 않는다: 알림은 단계를 받은 스택에만 간다(구독이 수명을 맡는다 — 스택이 먼저 사라지면 구독이 풀린다).
     */
    class SW_EDITOR_API UndoStepOwner
    {
    public:
        /** @brief 주인이 사라짐을 받는 델리게이트입니다(주인 id). */
        using ReleasedDelegate = Delegate<void( uint64 ownerID )>;

        UndoStepOwner();
        ~UndoStepOwner();
        UndoStepOwner( const UndoStepOwner& )            = delete;
        UndoStepOwner& operator=( const UndoStepOwner& ) = delete;
        uint64         getID() const { return _id; }
        /** @brief 사라질 때 @p onReleased 를 부르게 합니다. 구독이 먼저 사라지면 부르지 않습니다. */
        [[nodiscard]] Subscription subscribeReleased( const ReleasedDelegate& onReleased ) const { return _released.add( onReleased ); }

    private:
        uint64                                            _id;
        mutable MulticastDelegate<void( uint64 ownerID )> _released; ///< 주인의 코드 단계를 받은 스택들
    };

    class UndoRecorder;

    /**
     * @struct UndoStep
     * @brief 단계 하나 — 데이터 단계(함수 해시 + 인자 바이트) 또는 주인에 묶인 코드 단계입니다.
     * @details 코드 단계는 기록기(`UndoRecorder::push`)만 만든다. 아무 데서나 만들 수 있으면 주인 교체 · 편집 단계 번호 · 상호작용 쥐기를 부르는 곳마다 따로 짠다.
     *          언리얼은 트랜잭션 버퍼(`UTransBuffer`)에만, 유니티는 `Undo.RecordObject` 로만 기록한다.
     */
    struct UndoStep
    {
        uint64        _functionHash{ 0 }; ///< 처리기 이름 해시(0 이면 데이터 단계가 아니다)
        vector<uint8> _arguments{};       ///< 인자 바이트(`writeUndoArgument` 순서)

        /** @brief 실행할 것이 있으면 true 입니다. */
        bool isBound() const { return _functionHash != 0 || _transient.isBound(); }
        /** @brief 데이터 단계면 true 입니다(리로드 · 파일로 넘길 수 있다). */
        bool isPersistable() const { return _functionHash != 0; }
        /** @brief 단계가 쥔 바이트입니다. 데이터 단계는 인자 바이트, 코드 단계는 만들 때 적은 쥔 자료입니다(`CommandStack` 의 바이트 한도가 센다). */
        uint64 getHeldBytes() const { return static_cast<uint64>( _arguments.size() ) + _heldBytes; }
        /**
         * @brief @p context 의 스택에서 실행하고, 적용하지 못했으면 false 입니다(스택은 위치를 옮기지 않는다 — `CommandStack::undo`).
         * @details 코드 단계는 자기 답을 돌려준다(글 단계는 글을 읽지 못하면 false). 데이터 단계는 처리기가 없거나 인자를 읽지 못하면 경고하고 건너뛰며 true 다.
         *          데이터 단계는 오브젝트 상태 전체를 쥐어 하나를 건너뛰어도 다음 단계가 깨지지 않는데, 막으면 리로드로 처리기가 바뀐 옛 기록 아래를 영영 되돌릴 수 없다.
         */
        [[nodiscard]] SW_EDITOR_API bool execute( UndoStepContext& context ) const;

    private:
        friend class ::sw::CommandStack; // 주인 구독 · 주인별 빼기
        friend class UndoRecorder;       // 코드 단계를 만드는 유일한 곳

        /**
         * @brief 코드 단계로 만듭니다. 대상이 패널 인스턴스와 함께 사라질 때만 쓴다(파일 머리말). @p owner 가 사라지면 이 단계를 가진 명령이 빠진다.
         * @param heldBytes 람다가 값으로 쥔 자료(글 · 스냅샷)의 바이트입니다. 필수다. 적지 않으면 되돌리기 바이트 한도(감사 E-13)가 그 단계를 0 으로 세어
         *        문서 글을 쥔 단계가 쌓여도 한도에 닿지 않는다. 다른 곳의 기록을 가리키기만 하면 0 이다.
         */
        static UndoStep makeTransient( Delegate<bool()> step, const UndoStepOwner& owner, uint64 heldBytes )
        {
            UndoStep result;
            result._transient = std::move( step );
            result._ownerID   = owner.getID();
            result._pOwner    = &owner;
            result._heldBytes = heldBytes;
            return result;
        }

    private:
        Delegate<bool()>     _transient{};       ///< 주인에 묶인 코드 단계(맡기지 않는다). 적용했으면 true 를 돌려준다
        uint64               _ownerID{ 0 };      ///< 코드 단계의 주인(`UndoStepOwner::getID`)
        const UndoStepOwner* _pOwner{ nullptr }; ///< 코드 단계의 주인. 스택이 단계를 받을 때 사라짐 알림을 구독한다(그 뒤로는 쓰지 않는다)
        uint64               _heldBytes{ 0 };    ///< 코드 단계가 쥔 자료의 바이트(되돌리기 바이트 한도가 센다)
    };

    template <auto TFunction, typename TSignature = decltype( TFunction )>
    struct UndoStepFunction;

    /**
     * @struct UndoStepFunction
     * @brief 정적 함수 `TFunction` 을 데이터 단계로 부르는 틀입니다. `make` 가 처음 쓰일 때 처리기가 표에 오른다.
     */
    template <auto TFunction, typename... TArgs>
    struct UndoStepFunction<TFunction, void ( * )( TArgs... )>
    {
        /** @brief 이 함수의 처리기 열쇠입니다. 이 틀의 형식 키라 함수의 정규 이름(`TFunction`)과 문맥을 받는 판인지가 든다. */
        static constexpr uint64 getHash() { return Hash::computeTypeKey<UndoStepFunction>(); }

        /** @brief 인자를 읽어 함수를 부릅니다(문맥은 받지 않는 처리기다). */
        static bool invoke( Archive& arguments, [[maybe_unused]] UndoStepContext& context )
        {
            std::tuple<std::remove_cv_t<std::remove_reference_t<TArgs>>...> tupleArgument{};
            const bool                                                      bRead = std::apply( [&arguments]( auto&... value )
            { return ( readUndoArgument( arguments, value ) && ... ); }, tupleArgument );
            if ( bRead == false )
                return false;
            std::apply( TFunction, tupleArgument );
            return true;
        }

        /** @brief 인자를 바이트로 적은 단계를 만듭니다. */
        template <typename... TValues>
        static UndoStep make( const TValues&... values )
        {
            static_assert( sizeof...( TValues ) == sizeof...( TArgs ), "UndoStepFunction::make: argument count differs from the function" );
            (void)s_registrar; // 처음 쓰일 때 표에 오른다(정적 멤버 정의가 이 줄로 인스턴스화된다)
            Archive archive;
            ( writeUndoArgument( archive, static_cast<const std::remove_cv_t<std::remove_reference_t<TArgs>>&>( values ) ), ... );
            UndoStep result;
            result._functionHash = getHash();
            result._arguments.assign( archive.getData(), archive.getData() + archive.getSize() );
            return result;
        }

    private:
        static inline const UndoStepRegistrar s_registrar{ getHash(), &invoke };
    };

    /** @brief 첫 인자로 실행 문맥(`UndoStepContext&`)을 받는 처리기입니다 — 문맥은 적지 않고 실행할 때 넘긴다. */
    template <auto TFunction, typename... TArgs>
    struct UndoStepFunction<TFunction, void ( * )( UndoStepContext&, TArgs... )>
    {
        /** @brief 이 함수의 처리기 열쇠입니다. 이 틀의 형식 키라 함수의 정규 이름(`TFunction`)과 문맥을 받는 판인지가 든다. */
        static constexpr uint64 getHash() { return Hash::computeTypeKey<UndoStepFunction>(); }

        /** @brief 인자를 읽어 문맥과 함께 함수를 부릅니다. */
        static bool invoke( Archive& arguments, UndoStepContext& context )
        {
            std::tuple<std::remove_cv_t<std::remove_reference_t<TArgs>>...> tupleArgument{};
            const bool                                                      bRead = std::apply( [&arguments]( auto&... value )
            { return ( readUndoArgument( arguments, value ) && ... ); }, tupleArgument );
            if ( bRead == false )
                return false;
            std::apply( [&context]( auto&... value )
            { TFunction( context, value... ); }, tupleArgument );
            return true;
        }

        /** @brief 인자를 바이트로 적은 단계를 만듭니다. */
        template <typename... TValues>
        static UndoStep make( const TValues&... values )
        {
            static_assert( sizeof...( TValues ) == sizeof...( TArgs ), "UndoStepFunction::make: argument count differs from the function" );
            (void)s_registrar; // 처음 쓰일 때 표에 오른다(정적 멤버 정의가 이 줄로 인스턴스화된다)
            Archive archive;
            ( writeUndoArgument( archive, static_cast<const std::remove_cv_t<std::remove_reference_t<TArgs>>&>( values ) ), ... );
            UndoStep result;
            result._functionHash = getHash();
            result._arguments.assign( archive.getData(), archive.getData() + archive.getSize() );
            return result;
        }

    private:
        static inline const UndoStepRegistrar s_registrar{ getHash(), &invoke };
    };
} // namespace sw::editor

/** @brief 정적 함수 @p Function 을 인자 `...` 로 부르는 데이터 단계입니다(`UndoStep`). 예: `SW_UNDO_STEP( applyWeight, objectID, nodeIndex, before )`. */
#define SW_UNDO_STEP( Function, ... ) ::sw::editor::UndoStepFunction<&Function>::make( __VA_ARGS__ )
