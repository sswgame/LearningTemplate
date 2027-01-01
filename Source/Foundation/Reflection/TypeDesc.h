/**
 * @file TypeDesc.h
 * @brief 생성 코드(.gen.cpp)가 형식마다 내는 상수 서술자 표입니다. 등록(`TypeRegistry::registerType` · `registerEnum`)이 표를 한 번 돌아 리플렉션 정보를 짓습니다.
 * @details 언리얼 UHT 의 `FClassParams` · `FPropertyParams` · `FMetaDataPairParam`(정적 서술자 + 엔진의 공용 생성 함수 하나)과 같은 자리다. 형식마다 등록 코드를 펼치면
 *          생성 단위 수백 개가 같은 대입 · 소멸 사슬을 다시 최적화한다 — 생성 단위에는 상수와, 형식이 있어야 하는 호출(값 접근 · 호출 · 생성)만 남긴다.
 *          칸 차례가 곧 생성기(`CodeGenerator`)가 내는 차례다. 뒤쪽 칸은 기본값이 있어 적지 않은 만큼 글이 짧다 — 칸을 더하면 생성기와 함께 고친다.
 *          생성 코드와 리플렉션 구현만 include 한다(형식 정보 헤더 `TypeInfo.h` 를 읽는 단위는 표를 모른다). 거꾸로 이 헤더도 형식 정보(`TypeInfo` · `PropertyInfo` · `EnumInfo` ·
 *          `FunctionInfo`)를 모른다 — 형식 정보를 고쳐도 생성 단위가 다시 컴파일되지 않는다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"
#include "Core/Hash/Hash.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskArgs.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionFwd.h"

namespace sw
{
    struct DevValueType;
    struct LayoutSchemaBase;
    struct IContainerWrapper;
    struct ReflectEventOps;
    struct ReflectTypeOps;

    // ------------------------------------------------------------------------------
    // 1) 프로퍼티
    // ------------------------------------------------------------------------------

    /**
     * @brief 컨테이너의 한 단계입니다. 컨테이너 프로퍼티(`PropertyDesc::_pContainer`)는 맨 바깥 단계를, 단계는 안쪽 단계의 표를 가리킨다(`NestedContainerInfo` 로 짓는다).
     */
    struct NestedContainerDesc
    {
        ContainerCategory          _category;
        const utf8*                _pTypeName;        ///< 없으면 nullptr(프로퍼티의 형식 이름 그대로)
        const utf8*                _pElementTypeName; ///< 없으면 nullptr 이나 ""
        const utf8*                _pKeyTypeName;     ///< 없으면 nullptr 이나 ""
        const IContainerWrapper*   _pWrapper;         ///< `ContainerWrapperOf` 의 정적 객체다(상태가 없다 — 모듈의 수명)
        const NestedContainerDesc* _pElementNested;   ///< 원소가 컨테이너가 아니면 nullptr
    };

    /**
     * @brief 프로퍼티 하나의 서술자 줄(`static constexpr ::sw::PropertyDesc kArrProperty[]`)입니다.
     * @details 글은 리터럴, 함수는 캡처 없는 람다의 포인터, 래퍼는 정적 객체 주소라 표가 상수 초기화된다. 이름 해시는 따로 싣지 않는다 —
     *          intern 항목이 이미 갖고 있어(`PropertyInfo::getNameHash`) 둘째 사본은 낡을 수만 있다. 드문 칸은 곁 표의 주소라 흔한 줄은 세 칸이다.
     */
    struct PropertyDesc
    {
        /** @brief `PROPERTY( … )` 에 적은 런타임 메타데이터입니다. 적은 것이 없는 프로퍼티는 표가 없고 공유 기본값을 쓴다(힙 없음, `ReflectMetadataBox`). */
        struct MetadataDesc
        {
            /** @brief 글 칸 하나입니다. 넣을 자리를 `PropertyMetadata` 의 멤버 포인터로 적는다 — 칸 목록을 열거로 한 번 더 적지 않는다. */
            struct Text
            {
                string PropertyMetadata::* _pString{ nullptr };      ///< 글로 담는 칸. 이름 칸이면 nullptr
                hashed_string PropertyMetadata::* _pName{ nullptr }; ///< 이름으로 담는 칸. 글 칸이면 nullptr
                const utf8*                       _pText{ nullptr };

                constexpr Text( string PropertyMetadata::* pString, const utf8* pText ) noexcept
                    : _pString{ pString }
                    , _pText{ pText }
                {
                }
                constexpr Text( hashed_string PropertyMetadata::* pName, const utf8* pText ) noexcept
                    : _pName{ pName }
                    , _pText{ pText }
                {
                }
            };

            PropertyMetadataValues _values{};
            const Text*            _pText{ nullptr };
            uint32                 _textCount{ 0 };

            /** @brief 적은 값을 @p outMetadata 에 넣습니다. */
            SW_API void applyTo( PropertyMetadata& outMetadata ) const;
        };

        /** @brief 값 주소 · 알림 · 비트필드 · 옛 이름처럼 드문 칸입니다. 하나도 없으면 표가 없다. */
        struct BindingDesc
        {
            const utf8*               _pHandleTargetTypeName{ nullptr };
            const utf8* const*        _ppAlias{ nullptr }; ///< `_aliasCount` 개의 옛 이름
            PropertyValueAccessor     _pValueAccessor{ nullptr };
            PropertyRepNotifyFunction _pRepNotify{ nullptr };
            PropertySetBitFunction    _pSetBit{ nullptr };     ///< 비트필드면 그 비트만 세우는 함수
            size_t                    _ownerSize{ 0 };         ///< 비트필드의 주인 타입 크기(`resolveBitField`)
            StateValueFunction        _pStateValue{ nullptr }; ///< 상태 칸의 값 형식이 낸 상태 코덱(`StateIO::findStateValue`)
            uint32                    _aliasCount{ 0 };
            uint8                     _bExactName{ 0 };          ///< `PROPERTY( Name = … )` 로 직접 적은 이름이다(`PropertyInfo::_bExactName`)
            const DevValueType*       _pDevValueType{ nullptr }; ///< 개발 구성 칸의 값 형식 묶음(`DevValueTypeOf<T>::kType`). 배포 구성의 표에는 없다
        };

        const utf8*                _pName{};
        const utf8*                _pTypeName{};
        size_t                     _offset{}; ///< 비트필드 · 접근자 프로퍼티는 0
        const MetadataDesc*        _pMetadata{ nullptr };
        const NestedContainerDesc* _pContainer{ nullptr }; ///< 맨 바깥 단계. 컨테이너가 아니면 nullptr
        const BindingDesc*         _pBinding{ nullptr };
    };

    // ------------------------------------------------------------------------------
    // 2) 메서드 · 이벤트
    // ------------------------------------------------------------------------------
    /** @brief 함수나 이벤트의 인자 하나입니다. */
    struct FunctionParameterDesc
    {
        const utf8*           _pName{ "" };                      ///< 선언에 적힌 이름(없으면 ""). 적지 않은 줄도 빈 글이라 `string` 으로 옮길 때 nullptr 이 없다
        const utf8*           _pTypeName{};                      ///< 정규 타입 이름
        const utf8*           _pDefaultValue{ "" };              ///< 기본 인자 식 그대로(없으면 ""). 보여 주기만 한다
        const ReflectTypeOps* _pType{};                          ///< 이벤트 인자는 nullptr(`EventInfo::setOps` 가 채운다)
        const utf8*           _pHandleTargetTypeName{ nullptr }; ///< 타입 핸들 인자의 대상(아니면 nullptr)
        /** @brief 파서가 값으로 평가한 기본 인자 글입니다(`FunctionParameterInfo::_defaultArgument`). 빈 글은 그 형식의 기본 생성, nullptr 은 기본 인자 없음이다. */
        const utf8* _pDefaultArgument{ nullptr };
    };

    /** @brief 메서드(또는 생성자) 하나의 서술자 줄입니다 — 프로퍼티의 `PropertyDesc` 와 같은 자리(언리얼 UHT `FClassFunctionLinkInfo`). */
    struct FunctionDesc
    {
        using InvokeFunction = TaskValue ( * )( void* pObject, const TaskArgs& args );
        /** @brief 생성자 줄의 생성 함수입니다 — @p pObject 에 placement new 한 줄만 한다. 반환값(`TaskValue`) 만들기는 `invokeConstructor` 가 한 곳에서 한다. */
        using ConstructFunction = void ( * )( void* pObject, const TaskArgs& args );

        const utf8*                  _pName{};           ///< 표시 이름(생성자는 `$ctor`)
        const utf8*                  _pLookupName{};     ///< 찾는 이름(`_hashName` — 생성자는 인자 타입까지 붙인 이름)
        const utf8*                  _pReturnTypeName{}; ///< 정규 반환 타입 이름
        const ReflectTypeOps*        _pReturnType{};     ///< void · 생성자면 nullptr
        const FunctionParameterDesc* _pParameters{};
        uint32                       _parameterCount{};
        /** @brief 호출 함수입니다. 생성자 줄은 nullptr 이고 `_pConstruct` 를 쓴다. 둘 다 nullptr 인 줄은 등록에서 빠진다. */
        InvokeFunction _pInvoke{};
        /**
         * @brief 생성자 줄의 생성 함수입니다(아니면 nullptr). 파서가 더한 기본 생성자는 그 타입이 기본 생성 가능하지 않으면 nullptr 이다(`defaultConstructor`).
         * @details 생성 TU 마다 있어야 하는 것은 placement new 한 줄뿐이다 — 예전 `$ctor` 람다는 반환값 만들기 · 인자 버리기까지 타입마다 펼쳤다.
         */
        ConstructFunction      _pConstruct{ nullptr };
        FunctionMetadataValues _metadata{}; ///< 깃발 · 넷 역할 · 초당 상한

        /** @brief 파서가 더한 기본 생성자 줄입니다. 기본 생성할 수 없는 타입이면 생성 함수가 없어 등록에서 빠진다. */
        template <typename T>
        static constexpr FunctionDesc defaultConstructor( const utf8* pCtorName, const utf8* pVoidName );

        /** @brief 생성자 줄을 부릅니다 — `_pConstruct` 로 짓고 빈 값을 돌려준다. `FunctionInfo::_invoker` 가 이 줄에 묶인다(비인라인, 한 곳). */
        SW_API TaskValue invokeConstructor( void* pObject, const TaskArgs& args ) const;
        /** @brief 선언 사실 · 런타임 메타데이터를 적은 줄이면 true 입니다(아니면 공유 기본값을 쓴다). */
        constexpr bool hasMetadata() const noexcept { return _metadata._flags != FunctionMetadataFlag::None || _metadata._netRole != FunctionNetRole::Local || _metadata._maxCallsPerSecond != 0; }
    };

    /** @brief 이벤트 하나의 서술자 줄입니다. 이벤트는 표시 메타(에디터 메타데이터)만 받아 런타임 메타데이터 칸이 없다. */
    struct EventDesc
    {
        const utf8*                  _pName;
        size_t                       _offset; ///< 인스턴스 안 델리게이트 필드의 오프셋
        const FunctionParameterDesc* _pParameters;
        uint32                       _parameterCount;
        const ReflectEventOps*       _pOps; ///< `ReflectEventOpsOf<필드 타입>::kOps`
    };

    /**
     * @brief 파서가 더한 기본 생성자(`$ctor`)의 생성 함수입니다. 기본 생성할 수 없는 타입(참조 멤버 · 기본 생성자 없는 기반)은 `kConstruct` 가 nullptr 라 등록에서 빠진다.
     * @details 생성 코드의 `DescProvider<T>` 는 템플릿이 아닌 특수화라 `if constexpr` 로 본문을 버릴 수 없다 — 템플릿 안에서 가른다.
     */
    template <typename T>
    struct ReflectDefaultCtorOf
    {
        static void construct( void* pObject, const TaskArgs& )
        {
            if constexpr ( std::is_default_constructible_v<T> )
                sw_placement_new( pObject ) T();
        }
        static constexpr FunctionDesc::ConstructFunction kConstruct = std::is_default_constructible_v<T> ? &construct : nullptr;
    };

    template <typename T>
    constexpr FunctionDesc FunctionDesc::defaultConstructor( const utf8* pCtorName, const utf8* pVoidName )
    {
        return FunctionDesc{ pCtorName, pCtorName, pVoidName, nullptr, nullptr, 0u, nullptr, ReflectDefaultCtorOf<T>::kConstruct, { FunctionMetadataFlag::Constructor } };
    }

    // ------------------------------------------------------------------------------
    // 3) 타입 — 플래그 비트(`TypeDescFlag`)는 `TypeInfo::_flags` 와 함께 쓰므로 `ReflectionFwd.h` 에 있다
    // ------------------------------------------------------------------------------

    /**
     * @brief 타입 하나의 서술자입니다(언리얼 UHT `FClassParams`). 생성 코드의 `DescProvider<T>::getDesc` 가 상수로 짓고 `TypeRegistry::registerType` 이 읽습니다.
     * @details 적지 않은 칸은 기본값이다 — `withX` 가 적은 것만 채운 사본을 돌려준다(모두 상수 문맥).
     */
    struct TypeDesc
    {
        /**
         * @brief `FUNCTION( TestCallable )` 메서드 한 줄의 서술자입니다(생성 코드의 상수 표 `kArrDevMethod`, 배포 구성에는 없다). 호출 함수는 캡처 없는 람다의 포인터라 표가 상수 초기화된다.
         * @details 비공개 메서드를 테스트 · 개발 코드가 부르게 하는 길이다(언리얼 `UFUNCTION` 이 비공개여도 `ProcessEvent` 로 불리는 자리). 일반 메서드(`FunctionDesc`)와 달리 인자를 `TaskArgs` 로
         *          복사하지 않고 인자 주소 배열을 선언 형식 그대로 넘기므로 반사되지 않은 형식 · 참조 · 이동 전용 형식도 된다. 호출 틀과 서명 키는 `DevMethodSignature.h`.
         */
        struct DevMethodDesc
        {
            /** @brief @p pObject(정적 메서드면 nullptr)에 @p ppArgument 의 인자 주소들을 선언 형식대로 넘겨 부릅니다. 반환값은 @p pResult 자리에 만든다(void 면 nullptr). */
            using InvokeFunction = void ( * )( void* pObject, void* const* ppArgument, void* pResult );

            const utf8*    _pName;
            uint64         _signatureKey; ///< `DevMethodSignature<…>::kKey` — 선언 서명 `R( P... )` 의 형식 키(`noexcept` · `const` 한정은 뺀다)
            InvokeFunction _pInvoke;
        };

        /** @brief 내보낸 인터페이스 한 줄(`PROPERTY( Interface = I )`)입니다. */
        struct InterfaceDesc
        {
            const utf8* _pInterfaceFullyQualifiedName;
            uint32      _portOffset;
        };

        using DestroyFunction      = void ( * )( void* pInstance );
        using AddComponentFunction = void* ( * )( void* pOwner );

        const utf8*             _pName;
        const utf8*             _pFullyQualifiedName;
        const utf8*             _pParentFullyQualifiedName; ///< 부모가 없으면 ""
        const utf8*             _pModuleName;
        size_t                  _size;
        DestroyFunction         _pDestroyInstance{ nullptr };
        AddComponentFunction    _pAddComponent{ nullptr };
        ReflectValidateFunction _pReadValidate{ nullptr }; ///< `REFLECT( ReadValidate )` — 배포에서도 도는 읽기 검사(스키마 결합형 · 세이브 읽기가 오류면 거절)
        const LayoutSchemaBase* _pLayoutSchema{ nullptr };
        const ReflectValueOps*  _pValueOps{ nullptr }; ///< `REFLECT( Value )` — 값 하나로 싣는 형식의 함수 표(`ReflectValueOpsOf<T>::kOps`)
        const PropertyDesc*     _pProperty{ nullptr };
        const FunctionDesc*     _pMethod{ nullptr };
        const EventDesc*        _pEvent{ nullptr };
        const InterfaceDesc*    _pInterface{ nullptr };
        const utf8* const*      _ppRemovedField{ nullptr };
        const utf8* const*      _ppAlias{ nullptr };
        const utf8* const*      _ppRetiredTypeName{ nullptr };
        uint32                  _propertyCount{ 0 };
        uint32                  _methodCount{ 0 };
        uint32                  _eventCount{ 0 };
        uint32                  _interfaceCount{ 0 };
        uint32                  _removedFieldCount{ 0 };
        uint32                  _aliasCount{ 0 };
        uint32                  _retiredTypeNameCount{ 0 };
        uint32                  _version{ 0 };                             ///< `REFLECT( Version = N )`. 적지 않았으면 첫 판(0)
        TypeDescFlag            _flags{ TypeDescFlag::None };              ///< `TypeDescFlag` 비트
        uint32                  _alignment{ alignof( std::max_align_t ) }; ///< 인스턴스 정렬(`alignof`). 내장 타입은 기본값이다
        // 배포에서도 칸은 있다(늘 비어 있다) — 표를 내는 생성 코드만 배포 분기를 갖는다(린트 `dev-macros`: 런타임 모듈의 배포 분기를 늘리지 않는다).
        const PropertyDesc*  _pDevProperty{ nullptr }; ///< 개발 구성 칸(`withDevProperties`, `TypeInfo::_listDevProperty`)
        const DevMethodDesc* _pDevMethod{ nullptr };   ///< 개발 구성 메서드(`withDevMethods`, `TypeInfo::_listDevMethod`)
        uint32               _devPropertyCount{ 0 };
        uint32               _devMethodCount{ 0 };

        /** @brief C++ 타입 @p T 의 서술자입니다 — 크기 · 정렬과 소멸 함수를 채운다. */
        template <typename T>
        static constexpr TypeDesc of( const utf8* pName, const utf8* pFullyQualifiedName, const utf8* pParentFullyQualifiedName, const utf8* pModuleName )
        {
            static_assert( alignof( T ) <= std::numeric_limits<uint8>::max(), "TypeInfo keeps the alignment in one byte" );
            TypeDesc desc{ pName, pFullyQualifiedName, pParentFullyQualifiedName, pModuleName, sizeof( T ), &destroyInstance<T> };
            desc._alignment = static_cast<uint32>( alignof( T ) );
            return desc;
        }

        /** @brief 내장 타입(`ReflectBuiltins.xxx`)의 서술자입니다 — 이름이 곧 정규 이름이고 소멸 함수가 없다. */
        static constexpr TypeDesc makePrimitive( const utf8* pName, const utf8* pModuleName, const size_t size )
        {
            return TypeDesc{ pName, pName, "", pModuleName, size }.withFlags( TypeDescFlag::Primitive );
        }

        constexpr TypeDesc withFlags( const TypeDescFlag flags ) const
        {
            TypeDesc copy = *this;
            copy._flags   = EnumUtil::setFlag( copy._flags, flags );
            return copy;
        }
        constexpr TypeDesc withVersion( const uint32 version ) const
        {
            TypeDesc copy = *this;
            copy._version = version;
            return copy;
        }
        constexpr TypeDesc withAddComponent( const AddComponentFunction pAddComponent ) const
        {
            TypeDesc copy       = *this;
            copy._pAddComponent = pAddComponent;
            return copy;
        }
        constexpr TypeDesc withReadValidate( const ReflectValidateFunction pReadValidate ) const
        {
            TypeDesc copy       = *this;
            copy._pReadValidate = pReadValidate;
            return copy;
        }
        constexpr TypeDesc withLayoutSchema( const LayoutSchemaBase* pLayoutSchema ) const
        {
            TypeDesc copy       = *this;
            copy._pLayoutSchema = pLayoutSchema;
            return copy;
        }
        constexpr TypeDesc withValueOps( const ReflectValueOps* pValueOps ) const
        {
            TypeDesc copy   = *this;
            copy._pValueOps = pValueOps;
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withProperties( const PropertyDesc ( &arrProperty )[N] ) const
        {
            TypeDesc copy       = *this;
            copy._pProperty     = arrProperty;
            copy._propertyCount = static_cast<uint32>( N );
            return copy;
        }
        /**
         * @brief 혼자 적은 `PROPERTY( NoSave )` · `PROPERTY( CustomSave )` 의 개발 구성 칸 표입니다. 병합 목록에 들지 않고 `TypeInfo::requireCodeProperty` 만 찾는다.
         * @details 생성 코드가 `#if !defined( SW_SHIPPING )` 안에서만 부르므로 배포에서는 표가 없다.
         */
        template <size_t N>
        constexpr TypeDesc withDevProperties( const PropertyDesc ( &arrProperty )[N] ) const
        {
            TypeDesc copy          = *this;
            copy._pDevProperty     = arrProperty;
            copy._devPropertyCount = static_cast<uint32>( N );
            return copy;
        }
        /**
         * @brief `FUNCTION( TestCallable )` 메서드(비공개 포함)의 개발 구성 표입니다. `TypeInfo::requireDevMethod` 만 찾고 `findMethod` · 콘솔 · 이벤트 묶기 · 원격 호출은 보지 않는다.
         * @details 생성 코드가 `#if !defined( SW_SHIPPING )` 안에서만 부르므로 배포에서는 표가 없다.
         */
        template <size_t N>
        constexpr TypeDesc withDevMethods( const DevMethodDesc ( &arrMethod )[N] ) const
        {
            TypeDesc copy        = *this;
            copy._pDevMethod     = arrMethod;
            copy._devMethodCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withMethods( const FunctionDesc ( &arrMethod )[N] ) const
        {
            TypeDesc copy     = *this;
            copy._pMethod     = arrMethod;
            copy._methodCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withEvents( const EventDesc ( &arrEvent )[N] ) const
        {
            TypeDesc copy    = *this;
            copy._pEvent     = arrEvent;
            copy._eventCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withInterfaces( const InterfaceDesc ( &arrInterface )[N] ) const
        {
            TypeDesc copy        = *this;
            copy._pInterface     = arrInterface;
            copy._interfaceCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withAliases( const utf8* const ( &arrName )[N] ) const
        {
            TypeDesc copy    = *this;
            copy._ppAlias    = arrName;
            copy._aliasCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withRemovedFieldNames( const utf8* const ( &arrName )[N] ) const
        {
            TypeDesc copy           = *this;
            copy._ppRemovedField    = arrName;
            copy._removedFieldCount = static_cast<uint32>( N );
            return copy;
        }
        template <size_t N>
        constexpr TypeDesc withRetiredTypeNames( const utf8* const ( &arrName )[N] ) const
        {
            TypeDesc copy              = *this;
            copy._ppRetiredTypeName    = arrName;
            copy._retiredTypeNameCount = static_cast<uint32>( N );
            return copy;
        }

    private:
        template <typename T>
        static void destroyInstance( void* pInstance )
        {
            std::destroy_at( static_cast<T*>( pInstance ) );
        }
    };

    // ------------------------------------------------------------------------------
    // 4) 열거형
    // ------------------------------------------------------------------------------
    /** @brief 열거자마다 드는 값(`ENUMERATOR( Data = … )`)의 표입니다. 형식을 지운 주소라 읽는 쪽(`EnumNameCache::getEnumData<T>`)이 형식 키를 견준다. */
    struct EnumDataDesc
    {
        const void* _pValue{ nullptr }; ///< 열거자 값으로 색인하는 `T` 배열(그 모듈의 상수). 적지 않은 열거형이면 nullptr
        uint64      _typeKey{ 0 };      ///< `Hash::computeTypeKey<T>()`

        template <typename E, typename T>
        [[nodiscard]] static constexpr EnumDataDesc of( const EnumArray<E, T>& arrValue ) noexcept
        {
            return EnumDataDesc{ arrValue.data(), Hash::computeTypeKey<T>() };
        }
    };

    /**
     * @struct EnumInfoDesc
     * @brief 생성기가 열거형마다 내는 등록 설명자입니다 — 항목 표(이름 · 값 배열) 하나와 표식 이름만 담고, 이름 표 · 값 표 · 인덱스 목록은 `EnumInfo::createFromDesc` 가 짓는다.
     * @details 열거형마다 같은 맵 초기화 코드를 펼치지 않는다(magic_enum 이 이름 · 값 배열 하나에서 모든 조회를 푸는 것과 같은 모양). 값은 생성 코드에서
     *          `static_cast<int64>( E::X )` 라 컴파일러가 계산한다 — libclang 의 값을 숫자로 박지 않는다.
     */
    struct EnumInfoDesc
    {
        const utf8*                   _pName;
        const utf8*                   _pFullyQualifiedName;
        const utf8*                   _pModuleName;
        span<const NamedValue<int64>> _listEntry;    ///< 선언 순서의 열거자 전부(표식 열거자 포함)
        span<const NamedValue<int64>> _listRedirect; ///< 옛 열거자 이름 → 지금 값(`ValueAlias`)
        const utf8*                   _pInvalidName; ///< `Invalid` 표식 열거자 이름. 없으면 nullptr
        const utf8*                   _pCountName;   ///< `Count` 표식 열거자 이름(끝 열거자 `Count` 는 생성기가 자동으로 넣는다). 없으면 nullptr
        bool                          _bIsBitFlag;   //
        uint8                         _size;         ///< 열거형의 바이트 크기
        bool                          _bSigned;      ///< 밑바탕 타입이 부호 있는 정수다
        uint32                        _aliasCount{ 0 };
        const utf8* const*            _ppAlias{ nullptr }; ///< `ENUM( Alias = … )` 의 옛 이름 `_aliasCount` 개
        span<const NamedValue<int64>> _listText{};         ///< 열거자 고정 글 → 값(`ENUMERATOR( Text = … )`). 적은 열거형만 있고, 있으면 끝 표식을 뺀 열거자 전부다(생성기가 본다)
        EnumDataDesc                  _data{};             ///< 열거자마다 드는 값(`ENUMERATOR( Data = … )`)
    };
} // namespace sw
