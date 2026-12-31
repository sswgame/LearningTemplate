/**
 * @file DevValueType.h
 * @brief 개발 구성 칸(`PROPERTY( CustomSave )` · `PROPERTY( NoSave )` 단독)의 값을 걷는 묶음입니다. 개발 화면(`object.dump` · 인스펙터의 `DevStateText`)이 읽는다.
 * @details 컨테이너 래퍼(`ContainerWrapperOf`)는 원소가 `REFLECT()` 형식이고 직렬화할 수 있어야 한다. 이것은 읽기만 하므로 개발 전용 형식(`REFLECT( DevReflect )`)의 컨테이너 ·
 *          `unique_ptr` · 중첩 컨테이너도 받는다. 생성 코드가 개발 구성(`#if !defined( SW_SHIPPING )`)에서만 내므로 배포에는 함수가 없다.
 *          어떤 형식에 낼지는 파서가 정한다(`LayoutTypeAnalyzer::isDevStateReadable`) — 여기의 갈래는 그 판정이 벗기는 형식과 같아야 한다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectedValue.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief 값 형식 하나의 이름과 원소 걷기입니다. 상수 표라 등록한 모듈의 수명이다. */
    struct DevValueType
    {
        /** @brief 담는 형식(컨테이너 · optional · unique_ptr)이 담은 값 하나입니다. */
        struct Element
        {
            const void*         _pKey;     ///< 맵의 키. 맵이 아니면 nullptr
            const DevValueType* _pKeyType; ///< 맵이 아니면 nullptr
            const void*         _pValue;   ///< 부르는 동안만 유효하다(값으로 도는 반복자는 임시 객체다)
            const DevValueType* _pType;    ///< `_pValue` 의 형식
        };
        /** @brief 원소 하나를 받습니다. false 를 돌려주면 걷기를 멈춘다. */
        using VisitFunction = bool ( * )( void* pContext, const Element& element );

        /** @brief 정규 이름입니다(`ReflectBuiltinInfo::getReflectTypeName`). 담는 형식이면 nullptr 입니다. */
        hashed_string ( *_pGetTypeName )();
        /** @brief 담은 값들을 차례로 넘깁니다. 담는 형식이 아니면 nullptr 입니다. */
        void ( *_pVisitElements )( const void* pValue, VisitFunction visit, void* pContext );
    };

    /** @brief @p T 의 `DevValueType` 입니다. 생성 코드가 `&DevValueTypeOf<decltype( Self::칸 )>::kType` 으로 부른다. */
    template <typename T>
    struct DevValueTypeOf
    {
    private:
        /** @brief 값이 있을 수도 없을 수도 있는 형식입니다. 담은 값의 주소를 준다. */
        template <typename U>
        struct Holder : std::false_type
        {
        };
        template <typename U>
        struct Holder<expected<U, Absent>> : std::true_type
        {
            using Value = U;
            static const U* find( const expected<U, Absent>& value ) { return value.findValue(); }
        };
        template <typename U, typename TDeleter>
        struct Holder<unique_ptr<U, TDeleter>> : std::true_type
        {
            using Value = U;
            static const U* find( const unique_ptr<U, TDeleter>& value ) { return value.get(); }
        };

        template <typename U, typename = void>
        struct IsReflected : std::false_type
        {
        };
        template <typename U>
        struct IsReflected<U, std::void_t<decltype( U::swStaticTypeName() )>> : std::true_type
        {
        };
        template <typename U, typename = void>
        struct IsRange : std::false_type
        {
        };
        template <typename U>
        struct IsRange<U, std::void_t<decltype( std::declval<const U&>().begin() ), decltype( std::declval<const U&>().end() )>> : std::true_type
        {
        };
        template <typename U, typename = void>
        struct IsPair : std::false_type
        {
        };
        template <typename U>
        struct IsPair<U, std::void_t<decltype( std::declval<const U&>().first ), decltype( std::declval<const U&>().second )>> : std::true_type
        {
        };

        /** @brief 이름으로 답하는 형식입니다 — 글도 범위라 내장 표를 먼저, `begin()` 을 둔 반사 형식도 자기 칸으로 보이게 표지를 먼저 본다. */
        static constexpr bool kNamed    = ReflectBuiltinOf<T>::kIndex != ReflectBuiltinIndex::kNone || IsReflected<T>::value;
        static constexpr bool kElements = kNamed == false && ( Holder<T>::value || IsRange<T>::value );

        /** @brief 담는 형식의 이름은 짓지 않는다 — 맵처럼 긴 이름은 `ReflectTypeName` 의 상한을 넘는다. */
        static hashed_string getTypeName()
        {
            if constexpr ( kElements )
                return hashed_string{};
            else
                return ReflectBuiltinInfo::getReflectTypeName<T>();
        }

        static void visitElements( [[maybe_unused]] const void* pValue, [[maybe_unused]] const DevValueType::VisitFunction visit, [[maybe_unused]] void* pContext )
        {
            if constexpr ( kElements == false )
            {
                return;
            }
            else if constexpr ( Holder<T>::value )
            {
                using Value              = std::remove_cv_t<typename Holder<T>::Value>;
                const Value* const pHeld = Holder<T>::find( *static_cast<const T*>( pValue ) );
                if ( pHeld != nullptr )
                    (void)visit( pContext, DevValueType::Element{ nullptr, nullptr, pHeld, &DevValueTypeOf<Value>::kType } );
            }
            else
            {
                for ( const auto& element : *static_cast<const T*>( pValue ) )
                {
                    using ElementType = std::decay_t<decltype( element )>;
                    DevValueType::Element view{};
                    if constexpr ( IsPair<ElementType>::value )
                    {
                        using Key   = std::decay_t<decltype( element.first )>;
                        using Value = std::decay_t<decltype( element.second )>;
                        view        = DevValueType::Element{ std::addressof( element.first ), &DevValueTypeOf<Key>::kType, std::addressof( element.second ), &DevValueTypeOf<Value>::kType };
                    }
                    else
                    {
                        view = DevValueType::Element{ nullptr, nullptr, std::addressof( element ), &DevValueTypeOf<ElementType>::kType };
                    }
                    if ( visit( pContext, view ) == false )
                        return;
                }
            }
        }

    public:
        static constexpr DevValueType kType{ kElements ? nullptr : &getTypeName, kElements ? &visitElements : nullptr };
    };
} // namespace sw
