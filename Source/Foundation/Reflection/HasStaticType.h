/**
 * @file HasStaticType.h
 * @brief 리플렉션을 이용한 캐스트 도우미(`HasStaticType` · `TypeCastUtil::castTo`)와 캐스트가 읽는 `TypeInfo` 의 머리(`TypeCastHeader`)입니다.
 * @details `TypeInfo.h`(약 700 TU 에 닿는다)를 include 하지 않고도 파생 검사를 인라인으로 한다 — 게임 코드의 충돌 · 겹침 콜백처럼 등록부 없이 캐스트하는 자리가
 *          매번 줄 밖 호출을 치르지 않는다(언리얼 `UStruct::IsChildOf` 가 인라인 `StructBaseChainArray` 비교인 것과 같다).
 *          `TypeInfo` 는 전방 선언만 보여도 되도록 `TypeCastHeader` 를 맨 앞 멤버로 두고 `TypeCastHeader::of` 가 그 주소를 읽는다. 맨 앞이라는 것은 TypeInfo.cpp 의
 *          `static_assert` 가 지킨다. 표가 아직 없거나 만들 수 없으면 `tryCompare` 는 답하지 않고, 부르는 쪽이 줄 밖 느린 길(`TypeInfo::isDerivedFromSlow`)로 간다.
 */
#pragma once
#include "Core/Base/atomic.h"
#include "Core/CoreMinimal.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"

namespace sw
{

    struct TypeInfo;

    /**
     * @struct TypeCastHeader
     * @brief 캐스트가 읽는 `TypeInfo` 의 머리입니다. 표의 뜻과 비우는 때는 `TypeInfo::_castHeader` 의 설명을 본다.
     */
    struct TypeCastHeader
    {
        /** @brief 루트부터 자기까지의 이름(정규 이름의 intern 인덱스)입니다. 자기 자리는 `_ancestorDepth` 가 가리킨다. */
        mutable atomic<uint32> _arrAncestorNameIndex[constant::reflection::kAncestorDisplayDepth];
        /** @brief 표에서 자기 자리의 깊이입니다. Unknown 이면 아직 만들지 않았고, None 이면 만들 수 없어 부모 포인터를 따라간다. */
        mutable atomic<uint8> _ancestorDepth{ constant::reflection::kAncestorDepthUnknown };
        /**
         * @brief 레지스트리에 살아 있는 타입인지입니다. 모듈을 해제하면 항목을 지우지 않고 이 값을 내린다(묘비). 같은 정규 이름을 다시 등록하면 올린다. 사본은 늘 살아 있다.
         * @details 머리에 두는 까닭은 컴포넌트의 타입 캐시(`Component::getCachedTypeInfo`)가 `TypeInfo.h` 없이 인라인으로 읽게 하려는 것이다.
         */
        mutable atomic<uint8> _bAlive{ SW_TRUE };

        bool isAlive() const { return _bAlive.load( std::memory_order_acquire ) != SW_FALSE; }

        /**
         * @brief 두 표가 모두 섰으면 "이 타입이 @p target 이거나 그 파생인가" 를 @p outbDerived 에 담고 true 입니다. 어느 쪽이든 표가 없으면 false 입니다(느린 길).
         * @details `표[target 의 깊이] == target 의 이름` 한 번이다. 포인터가 아니라 이름을 비교하므로 레지스트리 밖 사본(테스트 목의 `StaticType()`)도 이름이 같으면 같은 타입이다.
         */
        [[nodiscard]] bool tryCompare( const TypeCastHeader& target, bool& outbDerived ) const
        {
            const uint8 selfDepth   = _ancestorDepth.load( std::memory_order_acquire );
            const uint8 targetDepth = target._ancestorDepth.load( std::memory_order_acquire );
            if ( selfDepth >= constant::reflection::kAncestorDisplayDepth || targetDepth >= constant::reflection::kAncestorDisplayDepth )
                return false;
            outbDerived = targetDepth <= selfDepth && _arrAncestorNameIndex[targetDepth].load( std::memory_order_relaxed ) ==
                                                          target._arrAncestorNameIndex[targetDepth].load( std::memory_order_relaxed );
            return true;
        }

        /** @brief @p pType 의 조상 표입니다(`TypeInfo` 의 맨 앞 멤버). @p pType 은 nullptr 이 아니어야 한다. */
        static const TypeCastHeader& of( const TypeInfo* pType ) { return *reinterpret_cast<const TypeCastHeader*>( pType ); }
    };

    template <typename T, typename = void>
    /// @brief T::StaticType()이 없으면 false
    struct HasStaticType : std::false_type
    {
    };

    template <typename T>
    /// @brief T::StaticType()이 있으면 true
    struct HasStaticType<T, std::void_t<decltype( T::StaticType() )>> : std::true_type
    {
    };

    template <typename T>
    inline constexpr bool HasStaticType_v = HasStaticType<T>::value;

    template <typename T, typename = void>
    /// @brief T 가 기반 클래스의 것을 물려받지 않고 자기 REFLECT_BODY 를 선언했는지 검사합니다
    struct HasOwnReflectBody : std::false_type
    {
    };

    template <typename T>
    struct HasOwnReflectBody<T, std::void_t<decltype( std::declval<const T>().swReflectSelf() )>>
        : std::is_same<std::remove_cv_t<std::remove_pointer_t<decltype( std::declval<const T>().swReflectSelf() )>>, T>
    {
    };

    template <typename T>
    inline constexpr bool HasOwnReflectBody_v = HasOwnReflectBody<T>::value;

    template <typename T, typename = void>
    /// @brief getTypeInfo() 멤버 함수 존재 여부
    struct HasGetTypeInfo : std::false_type
    {
    };

    template <typename T>
    struct HasGetTypeInfo<T, std::void_t<decltype( std::declval<const T>().getTypeInfo() )>> : std::true_type
    {
    };

    template <typename T>
    inline constexpr bool HasGetTypeInfo_v = HasGetTypeInfo<T>::value;

    template <typename T, typename = void>
    /// @brief getCachedTypeInfo() 멤버 함수가 있는지 여부입니다. 가상 getTypeInfo() 보다 이름 캐시를 먼저 보는 타입(Component)이 가집니다
    struct HasFindCachedTypeInfo : std::false_type
    {
    };

    template <typename T>
    struct HasFindCachedTypeInfo<T, std::void_t<decltype( std::declval<const T>().getCachedTypeInfo() )>> : std::true_type
    {
    };

    template <typename T>
    inline constexpr bool HasFindCachedTypeInfo_v = HasFindCachedTypeInfo<T>::value;

    /** @brief `TypeCastUtil::castTo` · `TypeCastUtil::isA` 가 쓰는 정적 타입 조회와 파생 검사입니다. */
    struct TypeCastUtil
    {

        /**
         * @brief @p pDerived 가 @p pBase 이거나 그 파생이면 true 입니다. 둘 중 하나가 nullptr 이면 false 입니다(`TypeInfo::isDerivedFrom` 과 같다).
         * @details 인라인이다 — 조상 표(`TypeCastHeader`, `TypeInfo` 의 맨 앞 멤버)만 보므로 이 헤더가 `TypeInfo.h`(약 700 TU 에 닿는다)를 끌지 않는다.
         *          표가 아직 없거나 만들 수 없는 드문 경우만 줄 밖 느린 길로 간다.
         */
        static bool isTypeDerivedFrom( const TypeInfo* pDerived, const TypeInfo* pBase )
        {
            if ( pDerived == nullptr || pBase == nullptr )
                return false;
            if ( pDerived == pBase )
                return true;
            bool bDerived = false;
            return TypeCastHeader::of( pDerived ).tryCompare( TypeCastHeader::of( pBase ), bDerived ) ? bDerived : isTypeDerivedFromSlow( pDerived, pBase );
        }

        /**
         * @brief T 의 정적 TypeInfo 입니다. `REFLECT_BODY()` 의 `StaticType()` 이 있으면 그것, 없으면 nullptr 입니다.
         * @details REFLECT 형식은 모두 REFLECT_BODY 가 필수라(파서가 강제) `StaticType()` 하나로 닿는다(`REFLECT( DevReflect )` 는 런타임에 없는 형식이라 뺀다).
         *          예전의 `ReflectTypeTraits<T>` 특수화는 .gen.cpp 안에만 있어 다른 번역 단위에서 답이 달랐다(ODR).
         * @details `castTo` 가 To 쪽을 이것으로 풉니다. 컴포넌트 목록을 도는 조회 루프는 이것을 루프 밖에서 한 번 구해
         *          `castTo( pSource, pToType )` 에 넘깁니다. 캐시 조회 하나(인라인 `StaticType()`, 1 ns 안쪽)를 컴포넌트마다 치르지 않습니다.
         */
        template <typename T>
        static const TypeInfo* findStaticType()
        {
            if constexpr ( HasStaticType_v<T> )
                return T::StaticType();
            else
                return nullptr;
        }

        /**
         * @brief To 의 TypeInfo 를 밖에서 받아 To* 로 캐스트합니다. 실패하면 nullptr 입니다. 조회 루프용입니다.
         * @details 업캐스트(To 가 From 의 기반)는 컴파일 타임에 끝나 런타임 비용이 0 입니다. 다운캐스트는 `getTypeInfo()` 가
         *          준 동적 타입의 조상 표를 한 번 봅니다(`TypeCastUtil::isTypeDerivedFrom`). 잠금 · 할당 · 이름 비교 · 걷기가 없습니다.
         *          To 에 정적 타입이 없으면 pToType 은 무시되고, To 가 From 의 파생이면 검사 없이 내려갑니다(리플렉션 밖 타입의
         *          규칙). 정적 타입 폴백은 `getTypeInfo()` 가 nullptr 일 때만 합니다. 동적 타입이 To 의 자손이 아니면
         *          그보다 위인 정적 타입도 자손일 리 없기 때문입니다.
         */
        template <typename To, typename From>
        static To* castTo( From* pSource, [[maybe_unused]] const TypeInfo* pToType )
        {
            if constexpr ( std::is_same_v<To, From> || std::is_base_of_v<To, From> )
            {
                return pSource;
            }
            else if constexpr ( HasStaticType_v<To> == false )
            {
                if constexpr ( std::is_base_of_v<From, To> )
                    return static_cast<To*>( pSource );
                else
                    return nullptr;
            }
            else
            {
                if ( pSource == nullptr || pToType == nullptr )
                    return nullptr;

                // 동적 타입. 이름 캐시가 있으면 가상 호출 없이(Component), 없으면 가상 getTypeInfo() 로 얻는다.
                const TypeInfo* pSourceType = nullptr;
                if constexpr ( HasFindCachedTypeInfo_v<From> )
                    pSourceType = pSource->getCachedTypeInfo();
                else if constexpr ( HasGetTypeInfo_v<From> )
                    pSourceType = pSource->getTypeInfo();
                if ( pSourceType == nullptr )
                    pSourceType = TypeCastUtil::findStaticType<From>();

                // 파생 검사는 조상 표의 인라인 비교다(`TypeCastUtil::isTypeDerivedFrom`). 측정(2026-10-30, Release, 엔진 컴포넌트): 이 판 약 1.2–1.4 ns,
                // `castTo<T>( p )` 약 2 ns(인라인 `StaticType()` 포함 — 처음 줄 밖 호출 셋일 때는 3.2 · 5.4 ns). 핫패스의 개별 캐스트에 써도 된다.
                // "타입 T 인 것을 모두 돌기" 는 캐스트가 싸도 전체 수에 비례하므로 등록부(`PrimitiveRegistry` 등)를 쓴다.
                if ( TypeCastUtil::isTypeDerivedFrom( pSourceType, pToType ) == false )
                    return nullptr;
                // C++ 상속이 없는 두 타입 사이를 주소 그대로 옮기면 다중 상속 교차 캐스트에서 오프셋이 틀린다. TypeInfo 가 파생이라 답해도 C++ 관계가 있어야 한다.
                static_assert( std::is_void_v<From> || std::is_base_of_v<From, To>, "castTo needs To to derive from From in C++ - a cross cast between unrelated bases keeps the wrong address" );
                return static_cast<To*>( pSource );
            }
        }

        /** @brief TypeInfo 상속 체인을 보고 To* 로 캐스트합니다. 실패하면 nullptr 입니다. 규칙은 위의 버전과 같습니다. */
        template <typename To, typename From>
        static To* castTo( From* pSource )
        {
            if constexpr ( std::is_same_v<To, From> || std::is_base_of_v<To, From> )
                return pSource;
            else
                return castTo<To>( pSource, TypeCastUtil::findStaticType<To>() );
        }

        /** @brief TypeInfo 상속 체인을 보고 const To* 로 캐스트합니다. 실패하면 nullptr 입니다. */
        template <typename To, typename From>
        static const To* castTo( const From* pSource )
        {
            return castTo<To>( const_cast<From*>( pSource ) );
        }

        /** @brief pSource가 To 타입이거나 To로부터 파생되었는지 검사합니다. */
        template <typename To, typename From>
        static bool isA( const From* pSource )
        {
            return castTo<To>( pSource ) != nullptr;
        }

    private:
        /** @brief 조상 표가 없는 쪽이 있을 때의 파생 검사입니다(`TypeInfo::isDerivedFromSlow` — 표를 만들거나 부모를 따라간다). 둘 다 nullptr 이 아니어야 한다. */
        SW_API static bool isTypeDerivedFromSlow( const TypeInfo* pType, const TypeInfo* pTarget );
    };

} // namespace sw
