/**
 * @file ReflectPropertyVisitor.h
 * @brief 리플렉션 칸을 도는 한 곳(`ReflectPropertyVisitor`)입니다 — 방문 순서(기반부터) · 역할 거르기 · 구조체 값과 시퀀스 원소로 내려가기를 여기 두고, 소비자(상태 해시 · 검증 · 직렬화 …)는 방문자만 씁니다.
 * @details 언리얼 `TFieldIterator<FProperty>` · `FPropertyValueIterator`(구조체 · 컨테이너 재귀), 유니티 `SerializedProperty.Next( enterChildren )` ·
 *          Unity.Properties `PropertyVisitor` 자리다. 칸마다 가상 호출이 들지 않게 방문자는 템플릿 인자로 받아 인라인한다. 가상 `IPropertyVisitor` 는 기각했다.
 *          - 방문 순서는 `TypeInfo::getPropertiesWithBase` 그대로다(기반부터, 파생이 같은 이름을 제자리에서 덮는다). `_bWithBase` 를 끄면 최상위 타입이 선언한 칸만이다.
 *          - 객체 주소가 nullptr 이면 스키마만 걷는다 — 칸은 알리고 `_pValue` 는 nullptr, 내려가지 않는다(문서 · 인스펙터 배치 · 기본값 풀이처럼 인스턴스 없이 칸을 보는 소비자).
 *          - 비트필드는 값 주소가 없다 — `_pValue` 가 nullptr 이고 방문자는 `_property.getValue<bool>( _pObject )` 로 읽는다(같은 바이트의 다른 비트를 덮지 않는다).
 *          - 내려가기(`_bIntoValues`)는 반사 구조체 값과, 원소가 반사 구조체인 시퀀스다. `_bIntoContainers` 를 함께 켜면 맵 값 · 중첩 컨테이너 안의 반사 구조체까지 내려간다
 *            (언리얼 `EPropertyValueIteratorFlags::FullRecursion` 자리). 맵 키는 정렬 · 해시 키라 내려가지 않는다. 잎 원소 · 잎 키는 그 컨테이너 칸으로만 알린다.
 *          - 잎 타입 하나를 모든 깊이에서 바꾸는 방문자는 `ReflectLeafRemapVisitor` 다(로드 배치가 저장 id 를 이 실행의 핸들로 옮긴다).
 */
#pragma once
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreMinimal.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <type_traits>

namespace sw
{
    /** @brief 방문자가 돌려주는 다음 걸음입니다. */
    enum class ReflectVisitFlow : uint8
    {
        Continue,     ///< 다음 칸(내려갈 수 있으면 그 안부터)
        SkipChildren, ///< 이 칸 안으로 내려가지 않는다
        Stop,         ///< 걷기를 멈춘다
    };

    /**
     * @brief 칸 역할(`PROPERTY( Replicated )` · `SaveGame` · `RuntimeState` · `Interp`)의 비트 집합입니다. 비면 모든 칸입니다.
     * @details 역할을 묻는 곳마다 메타데이터 플래그를 따로 읽지 않게 한 형식이다 — 걷는 쪽이 이 집합 하나로 거른다. 비트는 `PropertyMetadataFlag` 그대로다.
     */
    struct PropertyRoleMask
    {
        uint32 _bits{ 0 };

        static constexpr PropertyRoleMask makeAll() noexcept { return PropertyRoleMask{}; }
        static constexpr PropertyRoleMask makeReplicated() noexcept { return PropertyRoleMask{ PropertyMetadataFlag::kReplicated }; }
        static constexpr PropertyRoleMask makeSaveGame() noexcept { return PropertyRoleMask{ PropertyMetadataFlag::kSaveGame }; }
        static constexpr PropertyRoleMask makeRuntimeState() noexcept { return PropertyRoleMask{ PropertyMetadataFlag::kRuntimeState }; }
        static constexpr PropertyRoleMask makeInterp() noexcept { return PropertyRoleMask{ PropertyMetadataFlag::kInterp }; }

        constexpr PropertyRoleMask operator|( const PropertyRoleMask other ) const noexcept { return PropertyRoleMask{ _bits | other._bits }; }

        /** @brief 칸이 집합의 역할 하나라도 가지면(집합이 비면 늘) true 입니다. */
        bool matches( const PropertyMetadata& metadata ) const noexcept { return _bits == 0 || metadata.hasFlag( _bits ); }
    };

    /** @brief 방문한 칸 하나입니다. @p TObject 는 `void`(쓰기) 또는 `const void`(읽기)입니다. */
    template <typename TObject>
    struct ReflectVisitFieldOf
    {
        const TypeInfo&     _owner; ///< 걷는 타입(칸을 상속으로 받았어도 그 타입) — 내려간 구조체면 그 구조체 타입
        const PropertyInfo& _property;
        TObject*            _pObject; ///< 칸을 가진 객체의 주소
        TObject*            _pValue;  ///< 값 주소입니다. 비트필드는 nullptr — `_property.getValue<bool>( _pObject )` 로 읽는다
        uint32              _depth;   ///< 0 이 최상위입니다. 구조체 값 · 시퀀스 원소로 내려갈 때마다 하나 늘어난다
    };
    using ReflectVisitField      = ReflectVisitFieldOf<void>;
    using ReflectVisitConstField = ReflectVisitFieldOf<const void>;

    /** @brief 걷기 설정입니다. */
    struct ReflectVisitParams
    {
        PropertyRoleMask       _roleMask{};          ///< 이 역할의 칸만 알린다(최상위만 거른다 — 고른 칸 안의 구조체 칸은 모두 그 칸의 몫이다)
        uint8                  _bIntoValues     : 1; ///< 반사 구조체 값 · 구조체 원소 시퀀스로 내려간다
        uint8                  _bWithBase       : 1; ///< 최상위 타입의 기반 칸부터 돈다. 끄면 그 타입이 선언한 칸만이다(타입 단계마다 따로 도는 소비자 — `ReflectionDocWriter`)
        uint8                  _bIntoContainers : 1; ///< `_bIntoValues` 와 함께 켜면 맵 값 · 중첩 컨테이너 안의 반사 구조체까지 내려간다. 끄면 원소가 구조체인 평평한 시퀀스까지다
        [[maybe_unused]] uint8 _reserved        : 5;

        ReflectVisitParams() noexcept
            : _roleMask{}
            , _bIntoValues{ SW_FALSE }
            , _bWithBase{ SW_TRUE }
            , _bIntoContainers{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    namespace internal
    {
        /** @brief 방문자가 객체 끝 갈고리 `onObjectEnd( const TypeInfo&, TObject* pInstance, uint32 depth )` 를 가지면 true 입니다. */
        template <typename TVisitor, typename = void>
        struct ReflectVisitorObjectEnd : std::false_type
        {
        };
        template <typename TVisitor>
        struct ReflectVisitorObjectEnd<TVisitor, std::void_t<decltype( &TVisitor::onObjectEnd )>> : std::true_type
        {
        };

        /** @brief 방문자가 깊이 한도 갈고리 `ReflectVisitFlow onDepthLimit( const TypeInfo&, uint32 depth )` 를 가지면 true 입니다. */
        template <typename TVisitor, typename = void>
        struct ReflectVisitorDepthLimit : std::false_type
        {
        };
        template <typename TVisitor>
        struct ReflectVisitorDepthLimit<TVisitor, std::void_t<decltype( &TVisitor::onDepthLimit )>> : std::true_type
        {
        };
    } // namespace internal

    /**
     * @class ReflectPropertyVisitor
     * @brief 파일 머리말 참고. 레지스트리와 걷기 설정을 들고, 방문자를 받아 칸을 돕니다.
     * @details 방문자는 칸마다 부르는 `operator()` 에 더해 갈고리 둘을 골라 가질 수 있다.
     *          - `onObjectEnd( type, pInstance, depth )` — 한 객체의 칸(과 그 안)을 다 돈 뒤(객체 단위 검사 · 검증이 칸 뒤에 돈다).
     *          - `onDepthLimit( type, depth )` — 깊이 한도에 닿은 객체 앞에서. 돌려준 값이 그 자리의 걸음이다(Continue 면 그 갈래만 끊고 형제를 돈다).
     *            없으면 오류 로그를 남기고 걷기를 멈춘다 — 직렬화 · 해시는 덜 걸은 값을 성공으로 내면 안 된다.
     */
    class ReflectPropertyVisitor
    {
    public:
        ReflectPropertyVisitor( const TypeRegistry& registry, const ReflectVisitParams& params ) noexcept
            : _pRegistry{ &registry }
            , _params{ params }
        {
        }

        /**
         * @brief 최상위 칸만 도는 걷기입니다. 내려가지 않으므로 타입 표가 필요 없다 — 서비스 없이 부르는 직렬화(원시 칸만 든 구조체의 바이너리 쓰기)가 서비스에 묶이지 않는다.
         *        @p params 가 내려가기(`_bIntoValues`)를 켜면 멈춘다(내려가려면 타입 표로 구조체를 찾아야 한다).
         */
        explicit ReflectPropertyVisitor( const ReflectVisitParams& params ) noexcept
            : _pRegistry{ nullptr }
            , _params{ params }
        {
            SW_ASSERT( params._bIntoValues == SW_FALSE && "a walk into values needs the type registry" );
        }

        /**
         * @brief @p pInstance(타입 @p type 객체의 주소)의 칸을 돕니다. @p visitor 는 `ReflectVisitFlow( const ReflectVisitField& )` 입니다.
         * @return 방문자가 Stop 을 돌려줬으면 false 입니다.
         */
        template <typename TVisitor>
        bool visitProperties( const TypeInfo& type, void* pInstance, TVisitor&& visitor ) const
        {
            return visitObject<void>( type, pInstance, visitor, 0 ) != ReflectVisitFlow::Stop;
        }

        /** @brief 읽기만 하는 방문입니다. @p visitor 는 `ReflectVisitFlow( const ReflectVisitConstField& )` 입니다. */
        template <typename TVisitor>
        bool visitProperties( const TypeInfo& type, const void* pInstance, TVisitor&& visitor ) const
        {
            return visitObject<const void>( type, pInstance, visitor, 0 ) != ReflectVisitFlow::Stop;
        }

        /** @brief 타입 표입니다. 표 없이 만든 걷기(최상위만)에서 부르면 멈춘다. */
        const TypeRegistry& getRegistry() const noexcept
        {
            SW_ASSERT( _pRegistry != nullptr && "this walk was made without the type registry" );
            return *_pRegistry;
        }

        /** @brief @p prop 의 값이 반사 구조체면 그 타입입니다(내장 타입 · 열거형 · 등록되지 않은 이름은 nullptr). 프로퍼티의 묶음에서 읽어 값마다 이름을 찾지 않는다. */
        const TypeInfo* findValueStructType( const PropertyInfo& prop ) const { return prop.resolveValueFacts( getRegistry() ).findStructType(); }
        /** @brief @p prop 의 시퀀스 원소가 반사 구조체면 그 타입입니다. */
        const TypeInfo* findElementStructType( const PropertyInfo& prop ) const { return prop.resolveElementFacts( getRegistry() ).findStructType(); }

    private:
        template <typename TObject, typename TVisitor>
        ReflectVisitFlow visitObject( const TypeInfo& type, TObject* pInstance, TVisitor& visitor, const uint32 depth ) const
        {
            if ( constant::reflection::kValueLimits.allowsDepth( depth ) == false )
            {
                if constexpr ( internal::ReflectVisitorDepthLimit<std::decay_t<TVisitor>>::value )
                {
                    return visitor.onDepthLimit( type, depth );
                }
                else
                {
                    SW_LOG_ERROR_ID( "Reflection.ValueNestingTooDeep", "Walking '%#' went deeper than %# nested values - stopped; the rest of this value is not visited",
                                     type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    return ReflectVisitFlow::Stop;
                }
            }
            const PropertyListView listProperty = depth == 0 && _params._bWithBase == SW_FALSE ? PropertyListView{ type._listProperty } : type.getPropertiesWithBase();
            for ( const PropertyInfo& prop : listProperty )
            {
                if ( depth == 0 && _params._roleMask.matches( *prop._metadata ) == false )
                    continue;
                TObject* const                     pValue = pInstance != nullptr ? prop.getRawPointer( pInstance ) : nullptr;
                const ReflectVisitFieldOf<TObject> field{ type, prop, pInstance, pValue, depth };
                const ReflectVisitFlow             flow = visitor( field );
                if ( flow == ReflectVisitFlow::Stop )
                    return flow;
                const bool bIntoValue = _params._bIntoValues != SW_FALSE && pValue != nullptr;
                if ( flow == ReflectVisitFlow::SkipChildren || bIntoValue == false )
                    continue;
                if ( visitValue( prop, pValue, visitor, depth ) == ReflectVisitFlow::Stop )
                    return ReflectVisitFlow::Stop;
            }
            if constexpr ( internal::ReflectVisitorObjectEnd<std::decay_t<TVisitor>>::value )
                visitor.onObjectEnd( type, pInstance, depth );
            return ReflectVisitFlow::Continue;
        }

        template <typename TObject, typename TVisitor>
        ReflectVisitFlow visitValue( const PropertyInfo& prop, TObject* pValue, TVisitor& visitor, const uint32 depth ) const
        {
            if ( prop._bIsContainer == SW_FALSE )
            {
                const TypeInfo* pStruct = findValueStructType( prop );
                return pStruct != nullptr ? visitObject<TObject>( *pStruct, pValue, visitor, depth + 1 ) : ReflectVisitFlow::Continue;
            }
            if ( _params._bIntoContainers == SW_TRUE )
                return prop._container._wrapper != nullptr ? visitContainer<TObject>( pValue, prop._container, visitor, depth ) : ReflectVisitFlow::Continue;
            const ISequenceContainerWrapper* pSequence = prop.findFlatSequence();
            const TypeInfo*                  pElement  = pSequence != nullptr ? findElementStructType( prop ) : nullptr;
            if ( pElement == nullptr )
                return ReflectVisitFlow::Continue;
            return visitSequenceElements( *pSequence, pValue, [this, pElement, &visitor, depth]( TObject* pElementValue )
            { return visitObject<TObject>( *pElement, pElementValue, visitor, depth + 1 ); } );
        }

        /** @brief 컨테이너 @p pContainer(모양 @p shape)의 원소 · 맵 값 가운데 반사 구조체로 내려갑니다(`_bIntoContainers`). 중첩 컨테이너는 같은 깊이로 따라 들어간다. */
        template <typename TObject, typename TVisitor>
        ReflectVisitFlow visitContainer( TObject* pContainer, const NestedContainerInfo& shape, TVisitor& visitor, const uint32 depth ) const
        {
            if ( pContainer == nullptr || shape._wrapper == nullptr )
                return ReflectVisitFlow::Continue;
            const TypeInfo* pElement = shape._elementNested == nullptr ? getRegistry().findStructType( shape._elementTypeName ) : nullptr;
            if ( shape._elementNested == nullptr && pElement == nullptr )
                return ReflectVisitFlow::Continue;
            const auto visitElement = [this, &shape, pElement, &visitor, depth]( TObject* pElementValue )
            {
                return shape._elementNested != nullptr ? visitContainer<TObject>( pElementValue, *shape._elementNested, visitor, depth )
                                                       : visitObject<TObject>( *pElement, pElementValue, visitor, depth + 1 );
            };
            const ISequenceContainerWrapper* pSequence = shape._wrapper->asSequence();
            if ( pSequence != nullptr )
                return visitSequenceElements( *pSequence, pContainer, visitElement );
            const IMapContainerWrapper* pMap = shape._wrapper->asMap();
            if ( pMap == nullptr )
                return ReflectVisitFlow::Continue;
            // 맵 순회는 중간에 끊을 수 없어 멈춘 뒤의 항목은 건너뛰기만 한다.
            ReflectVisitFlow flow = ReflectVisitFlow::Continue;
            if constexpr ( std::is_const_v<TObject> )
            {
                pMap->forEach( pContainer, SW_DELEGATE_LAMBDA( MapForEachDelegate, [&flow, &visitElement]( const void*, const void* pMapValue )
                {
                    if ( flow != ReflectVisitFlow::Stop )
                        flow = visitElement( pMapValue );
                } ) );
            }
            else
            {
                pMap->forEachMutable( pContainer, SW_DELEGATE_LAMBDA( MapForEachMutableDelegate, [&flow, &visitElement]( const void*, void* pMapValue )
                {
                    if ( flow != ReflectVisitFlow::Stop )
                        flow = visitElement( pMapValue );
                } ) );
            }
            return flow == ReflectVisitFlow::Stop ? ReflectVisitFlow::Stop : ReflectVisitFlow::Continue;
        }

        /** @brief 시퀀스 @p pSequence(값 @p pContainer)의 원소마다 @p visitElement 를 부릅니다. Stop 이면 멈춘다. */
        template <typename TObject, typename TVisitElement>
        static ReflectVisitFlow visitSequenceElements( const ISequenceContainerWrapper& sequence, TObject* pContainer, TVisitElement&& visitElement )
        {
            const size_t elementCount = sequence.getSize( pContainer );
            for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
            {
                TObject* pElementValue = nullptr;
                if constexpr ( std::is_const_v<TObject> )
                    pElementValue = sequence.getElementConst( pContainer, elementIndex );
                else
                    pElementValue = sequence.getElement( pContainer, elementIndex );
                if ( visitElement( pElementValue ) == ReflectVisitFlow::Stop )
                    return ReflectVisitFlow::Stop;
            }
            return ReflectVisitFlow::Continue;
        }

    private:
        const TypeRegistry* _pRegistry; ///< 내려가는 걷기만 쓴다(최상위 걷기는 nullptr 이어도 된다)
        ReflectVisitParams  _params;
    };
} // namespace sw

namespace sw
{
    /**
     * @class ReflectLeafRemapVisitor
     * @brief 잎 타입 @p TLeaf 하나를 모든 깊이(구조체 값, 시퀀스 · set 원소, 맵 키 · 값, 중첩 컨테이너)에서 제자리로 바꾸는 `ReflectPropertyVisitor` 의 방문자입니다.
     * @details 쓰기 쪽(타입 처리기)은 값이 어느 깊이에 있든 잎마다 불리므로, 읽은 뒤 잎을 옮기는 쪽도 같은 깊이를 봐야 쓰기와 읽기가 대칭이다
     *          (`GameObjectHandle` 을 저장 id 로 적고, 읽은 뒤 이 실행의 오브젝트로 옮기기 — `ObjectStateBatch::resolveObjectReferences`).
     *          구조체로 내려가는 일은 걷기(`makeVisitParams`)가 하고, 이 방문자는 칸마다 잎을 바꾸거나 잎이 든 컨테이너를 고친다.
     *          - 각 깊이에서 필드 거르기(@p TFieldFilter, 보통 `PropertySerializer::shouldSerializeProperty`)가 false 인 필드는 내려가지 않는다. 읽지 않은 필드는 지금 값이다.
     *          - 순서 컨테이너는 제자리에서 고치고, set 의 잎 원소와 map 의 잎 키는 빼고 다시 넣는다.
     *          - 제자리에서 고칠 수 없는 잎(구조체 · 컨테이너를 원소로 가진 set 안의 잎, 구조체 키 안의 잎)이 있으면 `takeRemapFailed` 이 true 다.
     *            부르는 쪽이 로드 오류로 처리한다. 그 잎을 그대로 두면 다른 실행의 id 가 남는다.
     *          - 잎을 품을 수 없는 타입은 타입 그래프로 한 번 판정해 기억하고(`_mapTypeHoldsLeaf`) 내려가지 않는다. 큰 씬 로드에서도 잎이 없는 컴포넌트는 비용이 없다.
     *          @p TFieldFilter 는 `bool( const TypeInfo& owner, const PropertyInfo& prop )`, @p TRemap 은 `TLeaf( const TLeaf&, const PropertyInfo& leafProperty )` 다.
     *          뒤의 인자는 그 잎이 든 필드다(컨테이너 원소 · 키도 그 컨테이너 필드).
     */
    template <typename TLeaf, typename TFieldFilter, typename TRemap>
    class ReflectLeafRemapVisitor
    {
        static_assert( std::is_trivially_copyable_v<TLeaf>, "잎은 set 에서 빼고 다시 넣을 때 바이트로 복사한다" );

    public:
        ReflectLeafRemapVisitor( const TypeRegistry& registry, const hashed_string& leafTypeName, TFieldFilter filter, TRemap remap )
            : _registry{ registry }
            , _leafTypeName{ leafTypeName }
            , _filter{ std::move( filter ) }
            , _remap{ std::move( remap ) }
            , _mapTypeHoldsLeaf{}
            , _mapActiveDepth{}
            , _listPending{}
            , _cycleDepth{ kNoCycleDepth }
            , _bRemapFailed{ SW_FALSE }
        {
        }

        /** @brief 이 방문자와 함께 쓸 걷기 설정입니다(구조체 값 · 컨테이너 안까지 내려간다). */
        static ReflectVisitParams makeVisitParams() noexcept
        {
            ReflectVisitParams params;
            params._bIntoValues     = SW_TRUE;
            params._bIntoContainers = SW_TRUE;
            return params;
        }

        /** @brief 타입 @p type 이 어느 깊이에든 잎을 품을 수 있으면 true 입니다(타입 그래프로 판정하고 기억한다). false 면 걸을 필요가 없습니다. */
        bool hasLeaf( const TypeInfo& type ) { return typeHoldsLeaf( type ); }

        /** @brief 지난 호출 뒤로 고칠 수 없는 잎이 있었으면 true 를 돌려주고 지웁니다. 최상위 칸마다 물어 그 칸의 이름으로 알린다. */
        [[nodiscard]] bool takeRemapFailed()
        {
            const bool bRemapFailed = _bRemapFailed == SW_TRUE;
            _bRemapFailed           = SW_FALSE;
            return bRemapFailed;
        }

        /** @brief 칸 하나입니다. 잎은 바꾸고, 잎이 든 컨테이너는 고치고, 잎을 품은 구조체(원소)면 걷기가 내려가게 Continue 입니다. */
        ReflectVisitFlow operator()( const ReflectVisitField& field )
        {
            const PropertyInfo& prop      = field._property;
            const bool          bHasValue = prop._bIsBitField != SW_TRUE && field._pValue != nullptr;
            if ( bHasValue == false || _filter( field._owner, prop ) == false )
                return ReflectVisitFlow::SkipChildren;
            _pLeafProperty = &prop;
            if ( prop._bIsContainer == SW_FALSE )
            {
                if ( prop._typeName == _leafTypeName )
                {
                    TLeaf* pLeaf = static_cast<TLeaf*>( field._pValue );
                    *pLeaf       = _remap( *pLeaf, prop );
                    return ReflectVisitFlow::SkipChildren;
                }
                const TypeInfo* pStruct = findStruct( prop._typeName );
                return pStruct != nullptr && typeHoldsLeaf( *pStruct ) ? ReflectVisitFlow::Continue : ReflectVisitFlow::SkipChildren;
            }
            if ( prop._container._wrapper == nullptr )
                return ReflectVisitFlow::SkipChildren;
            const NestedContainerInfo& shape = prop._container;
            if ( shapeHoldsLeaf( shape ) == false )
                return ReflectVisitFlow::SkipChildren;
            bool bVisitInside = true;
            if ( remapContainer( field._pValue, shape, bVisitInside ) == false )
                _bRemapFailed = SW_TRUE;
            return bVisitInside ? ReflectVisitFlow::Continue : ReflectVisitFlow::SkipChildren;
        }

    private:
        /**
         * @brief 컨테이너 @p pContainer(모양 @p shape)의 잎 원소 · 잎 값 · 잎 키를 바꿉니다. 구조체 원소 · 값은 걷기의 몫이라 건드리지 않습니다.
         * @param outVisitInside 걷기가 안으로 내려가면 안 되면(원소가 정렬 · 해시 키인 set 의 구조체 원소) false 로 바꿉니다.
         * @return 고칠 수 없는 잎이 있으면 false 입니다(나머지는 바꾼다).
         */
        bool remapContainer( void* pContainer, const NestedContainerInfo& shape, bool& outVisitInside )
        {
            const bool bHasContainer = pContainer != nullptr && shape._wrapper != nullptr;
            if ( bHasContainer == false || shapeHoldsLeaf( shape ) == false )
                return true;
            const ISequenceContainerWrapper* pSequence = shape._wrapper->asSequence();
            if ( pSequence != nullptr )
                return remapSequence( pContainer, *pSequence, shape, outVisitInside );
            const IMapContainerWrapper* pMap = shape._wrapper->asMap();
            return pMap == nullptr || remapMap( pContainer, *pMap, shape, outVisitInside );
        }

        bool remapSequence( void* pContainer, const ISequenceContainerWrapper& sequence, const NestedContainerInfo& shape, bool& outVisitInside )
        {
            const size_t elementCount = sequence.getSize( pContainer );
            const bool   bLeafElement = shape._elementNested == nullptr && shape._elementTypeName == _leafTypeName;
            if ( sequence.allowsInPlaceElementWrite() == false )
            {
                // 원소가 곧 정렬 · 해시 키인 set 이다. 잎 원소는 옮긴 값으로 빼고 다시 넣고, 잎을 품은 원소(구조체 · 컨테이너)는 고칠 수 없다.
                if ( bLeafElement == false )
                {
                    outVisitInside = false;
                    return false;
                }
                vector<TLeaf> listLeaf;
                listLeaf.reserve( elementCount );
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    listLeaf.push_back( _remap( *static_cast<const TLeaf*>( sequence.getElementConst( pContainer, elementIndex ) ), *_pLeafProperty ) );
                }
                sequence.clear( pContainer );
                bool bAllAppended = true;
                for ( size_t elementIndex = 0; elementIndex < listLeaf.size(); ++elementIndex )
                {
                    const TLeaf leaf = listLeaf[elementIndex];
                    bAllAppended     = sequence.appendElement( pContainer, elementIndex, SW_DELEGATE_LAMBDA( ElementFillDelegate, [leaf]( void* pElement )
                        {
                        Memory::copy( pElement, &leaf, sizeof( TLeaf ) );
                        return true;
                    } ) ) && bAllAppended;
                }
                return bAllAppended;
            }
            if ( bLeafElement )
            {
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    TLeaf* pLeaf = static_cast<TLeaf*>( sequence.getElement( pContainer, elementIndex ) );
                    *pLeaf       = _remap( *pLeaf, *_pLeafProperty );
                }
                return true;
            }
            if ( shape._elementNested == nullptr )
                return true; // 구조체 원소는 걷기가 내려간다
            bool bAllRemapped = true;
            for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
            {
                bAllRemapped = remapContainer( sequence.getElement( pContainer, elementIndex ), *shape._elementNested, outVisitInside ) && bAllRemapped;
            }
            return bAllRemapped;
        }

        bool remapMap( void* pContainer, const IMapContainerWrapper& map, const NestedContainerInfo& shape, bool& outVisitInside )
        {
            // 값부터 제자리에서 바꾼다(잎, 중첩 컨테이너). 구조체 값은 걷기가 내려간다.
            bool bAllRemapped = true;
            if ( shape._elementNested != nullptr || shape._elementTypeName == _leafTypeName )
            {
                map.forEachMutable( pContainer, SW_DELEGATE_LAMBDA( MapForEachMutableDelegate, [this, &shape, &bAllRemapped, &outVisitInside]( const void*, void* pValue )
                {
                    if ( shape._elementNested != nullptr )
                    {
                        bAllRemapped = remapContainer( pValue, *shape._elementNested, outVisitInside ) && bAllRemapped;
                        return;
                    }
                    TLeaf* pLeaf = static_cast<TLeaf*>( pValue );
                    *pLeaf       = _remap( *pLeaf, *_pLeafProperty );
                } ) );
            }
            if ( shape._keyTypeName == _leafTypeName )
                return reinsertLeafKeys( pContainer, map ) && bAllRemapped;
            // 구조체 키 안의 잎은 정렬 · 해시의 기준이라 고칠 수 없다.
            const TypeInfo* pKeyStruct           = findStruct( shape._keyTypeName );
            const bool      bLeafInsideStructKey = pKeyStruct != nullptr && typeHoldsLeaf( *pKeyStruct ) && map.getSize( pContainer ) > 0;
            if ( bLeafInsideStructKey )
                return false;
            return bAllRemapped;
        }

        /** @brief 잎 키는 제자리에서 고칠 수 없다. 값을 밖에 복사해 두고, 비운 뒤 옮긴 키로 다시 넣습니다. */
        bool reinsertLeafKeys( void* pContainer, const IMapContainerWrapper& map )
        {
            constexpr size_t kAlignment  = 64;
            const size_t     valueStride = ( map.getValueSize() + kAlignment - 1 ) / kAlignment * kAlignment;
            const size_t     entryCount  = map.getSize( pContainer );
            if ( entryCount == 0 )
                return true;
            const MemoryBlock valueBlock  = MemoryBlock::allocateAligned( valueStride * entryCount, kAlignment );
            uint8* const      pValueBlock = valueBlock.getAs<uint8>();
            vector<TLeaf>     listKey;
            listKey.reserve( entryCount );
            // 걷는 동안 쓰는 칸이 여섯이라 람다 캡처가 인라인 버퍼(40 B)를 넘는다 — 한 구조체에 두고 메서드로 묶는다.
            struct KeyCopy
            {
                ReflectLeafRemapVisitor&    _visitor;
                const IMapContainerWrapper& _map;
                uint8* const                _pValueBlock;
                const size_t                _valueStride;
                vector<TLeaf>&              _listKey;
                bool                        _bCopied;

                void copyEntry( const void* pKey, const void* pValue )
                {
                    void* pSlot = _pValueBlock + _valueStride * _listKey.size();
                    _map.defaultConstructValue( pSlot );
                    _bCopied = _map.copyValue( pSlot, pValue ) && _bCopied;
                    _listKey.push_back( _visitor._remap( *static_cast<const TLeaf*>( pKey ), *_visitor._pLeafProperty ) );
                }
            };
            KeyCopy keyCopy{ *this, map, pValueBlock, valueStride, listKey, true };
            map.forEach( pContainer, SW_DELEGATE_METHOD( MapForEachDelegate, &KeyCopy::copyEntry, &keyCopy ) );
            const bool bCopied = keyCopy._bCopied;
            if ( bCopied )
            {
                map.clear( pContainer );
                for ( size_t entryIndex = 0; entryIndex < listKey.size(); ++entryIndex )
                {
                    map.insertKeyValue( pContainer, &listKey[entryIndex], pValueBlock + valueStride * entryIndex );
                }
            }
            for ( size_t entryIndex = 0; entryIndex < listKey.size(); ++entryIndex )
            {
                map.destroyValue( pValueBlock + valueStride * entryIndex );
            }
            return bCopied;
        }

        /** @brief 이름이 리플렉션 구조체(내장 값 타입이 아님)이면 그 타입입니다. */
        const TypeInfo* findStruct( const hashed_string& typeName ) const
        {
            return typeName == _leafTypeName ? nullptr : _registry.findStructType( typeName );
        }

        bool shapeHoldsLeaf( const NestedContainerInfo& shape )
        {
            if ( shape._elementTypeName == _leafTypeName || shape._keyTypeName == _leafTypeName )
                return true;
            if ( shape._elementNested != nullptr && shapeHoldsLeaf( *shape._elementNested ) )
                return true;
            const TypeInfo* pElement = findStruct( shape._elementTypeName );
            const TypeInfo* pKey     = findStruct( shape._keyTypeName );
            return ( pElement != nullptr && typeHoldsLeaf( *pElement ) ) || ( pKey != nullptr && typeHoldsLeaf( *pKey ) );
        }

        /**
         * @brief 타입이 어느 깊이에든 잎을 품을 수 있는지(필드 거르기와 관계없이 타입 그래프로) 판정합니다.
         * @details 진행 중인 조상을 다시 만나면 그 걸음은 "아니요" 로 끊는다. 그 "아니요" 에 기대 거짓이 된 타입은 기억하지 않고 `_listPending` 에 두었다가,
         *          조상(순환의 뿌리)이 끝날 때 그 답을 함께 받는다. 한 순환 안의 타입은 서로 닿아 답이 같다(Tarjan SCC).
         *          끊은 "아니요" 를 바로 기억하면 A{ vector<B>, 잎 } · B{ vector<A> } 에서 A 를 먼저 물을 때 B 가 거짓으로 굳어 B 안의 잎을 옮기지 않는다.
         */
        bool typeHoldsLeaf( const TypeInfo& type )
        {
            const auto memoIt = _mapTypeHoldsLeaf.find( &type );
            if ( memoIt != _mapTypeHoldsLeaf.end() )
                return memoIt->second;
            const auto activeIt = _mapActiveDepth.find( &type );
            if ( activeIt != _mapActiveDepth.end() )
            {
                _cycleDepth = activeIt->second < _cycleDepth ? activeIt->second : _cycleDepth;
                return false;
            }
            const uint32 depth           = static_cast<uint32>( _mapActiveDepth.size() );
            const uint32 outerCycleDepth = _cycleDepth;
            const size_t pendingMark     = _listPending.size();
            _mapActiveDepth.emplace( &type, depth );
            _cycleDepth = kNoCycleDepth;
            bool bHolds = false;
            for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
            {
                if ( prop._bIsContainer == SW_TRUE )
                {
                    bHolds = prop._container._wrapper != nullptr && shapeHoldsLeaf( prop._container );
                }
                else
                {
                    const TypeInfo* pStruct = findStruct( prop._typeName );
                    bHolds                  = prop._typeName == _leafTypeName || ( pStruct != nullptr && typeHoldsLeaf( *pStruct ) );
                }
                if ( bHolds )
                    break;
            }
            _mapActiveDepth.erase( &type );
            const bool bWaitsForAncestor = bHolds == false && _cycleDepth < depth;
            if ( bWaitsForAncestor )
            {
                _listPending.push_back( &type );
                _cycleDepth = _cycleDepth < outerCycleDepth ? _cycleDepth : outerCycleDepth;
                return false;
            }
            // 이 타입 뒤에 쌓인 대기 타입은 이 타입과 한 순환이라 같은 답을 받는다(참이면 순환 전체가 잎에 닿는다).
            _mapTypeHoldsLeaf[&type] = bHolds;
            for ( size_t pendingIndex = pendingMark; pendingIndex < _listPending.size(); ++pendingIndex )
            {
                _mapTypeHoldsLeaf[_listPending[pendingIndex]] = bHolds;
            }
            _listPending.resize( pendingMark );
            _cycleDepth = outerCycleDepth;
            return bHolds;
        }

        static constexpr uint32 kNoCycleDepth = std::numeric_limits<uint32>::max(); ///< 진행 중인 조상을 만나지 않았다

    private:
        const TypeRegistry&                    _registry;
        hashed_string                          _leafTypeName;
        TFieldFilter                           _filter;
        TRemap                                 _remap;
        const PropertyInfo*                    _pLeafProperty{ nullptr }; ///< 지금 고치는 칸이다. `_remap` 이 잎과 함께 받는다(타입 핸들의 대상 타입이 칸에 있다)
        unordered_map<const TypeInfo*, bool>   _mapTypeHoldsLeaf;
        unordered_map<const TypeInfo*, uint32> _mapActiveDepth; ///< 판정 중인 타입과 그 걸음 깊이
        vector<const TypeInfo*>                _listPending;    ///< 진행 중인 조상에 기대 거짓이 된 타입. 그 조상이 끝날 때 답을 받는다
        uint32                                 _cycleDepth;     ///< 지금 걸음이 만난 진행 중 조상의 가장 얕은 깊이(없으면 `kNoCycleDepth`)
        uint8                                  _bRemapFailed : 1;
    };
} // namespace sw
