/**
 * @file TypeInfo.h
 * @brief 형식 하나의 리플렉션 정보입니다.
 * @details `GameObject.h` · `Component.h` 를 거쳐 TU 약 700 개가 읽는 묶음 헤더다(EnumInfo · FunctionInfo · PropertyInfo). 속성 키를 더할 때마다 바뀌는 메타데이터 구조
 *          (`TypeMetadata` · `PropertyMetadata` · `FunctionMetadata`)는 `PropertyMetadata.h` 에 있고 여기서는 `ReflectMetadataBox` 로만 든다 — 메타데이터 칸을 읽는 인라인 본문을 두지 않는다.
 *          옛 껍데기 `ReflectionTypes.h`(이 헤더 하나만 포함했다)는 지웠다(헤더 팬인 다이어트 ④).
 */
#pragma once
#include "Core/ReflectionSchema/ReflectionConstants.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeCastHeader.h"

namespace sw
{
    /** @brief `TypeInfo` 가 든 개발 메서드 한 줄입니다(`DevMethodDesc` 의 이름을 해시 문자열로 옮긴 것, 호출 형식은 `DevMethodDesc::InvokeFunction` 과 같다). */
    struct DevMethodInfo
    {
        hashed_string _name;
        uint64        _signatureKey;
        void ( *_pInvoke )( void* pObject, void* const* ppArgument, void* pResult );
    };

    /**
     * @brief 상속 포함 프로퍼티 목록의 읽기 뷰입니다(`TypeInfo::getPropertiesWithBase`). 원소는 그 프로퍼티를 선언한 타입의 `_listProperty` 에 있습니다.
     * @details 상속된 프로퍼티는 선언 타입의 원소를 가리키므로, 다른 타입의 등록이나 해제에 영향을 받지 않습니다.
     *          포인터는 선언 타입이 다시 등록되거나 해제될 때까지 유효합니다. 부모가 없으면 포인터 배열을 만들지 않고 `_listProperty`를 그대로 씁니다.
     */
    class PropertyListView
    {
    public:
        class Iterator
        {
        public:
            Iterator( const PropertyInfo* pValue, const PropertyInfo* const* ppItem ) noexcept
                : _pValue{ pValue }
                , _ppItem{ ppItem }
            {
            }
            const PropertyInfo& operator*() const noexcept { return _ppItem != nullptr ? **_ppItem : *_pValue; }
            const PropertyInfo* operator->() const noexcept { return &**this; }
            Iterator&           operator++() noexcept
            {
                if ( _ppItem != nullptr )
                    ++_ppItem;
                else
                    ++_pValue;
                return *this;
            }
            bool operator==( const Iterator& other ) const noexcept { return _pValue == other._pValue && _ppItem == other._ppItem; }
            bool operator!=( const Iterator& other ) const noexcept { return ( *this == other ) == false; }

        private:
            const PropertyInfo*        _pValue; ///< 값 배열을 볼 때의 위치(`_ppItem` 이 nullptr 일 때)
            const PropertyInfo* const* _ppItem; ///< 포인터 배열을 볼 때의 위치
        };

        /** @brief 값 배열(부모 없는 타입의 `_listProperty`)을 봅니다. */
        PropertyListView( const PropertyInfo* pValues, size_t count ) noexcept
            : _pValues{ pValues }
            , _ppItems{ nullptr }
            , _count{ count }
        {
        }
        /** @brief 선언 목록(`TypeInfo::_listProperty`)을 그대로 봅니다 — 목록을 받는 도구(`PropertySerializer::findPropertyIndexByKey`)에 자기 선언만 넘길 때 쓴다. */
        PropertyListView( const vector<PropertyInfo>& listProperty ) noexcept // NOLINT(google-explicit-constructor): 선언 목록도 같은 뷰로 받는다
            : PropertyListView{ listProperty.data(), listProperty.size() }
        {
        }
        /** @brief 포인터 배열(상속 병합 목록)을 봅니다. */
        PropertyListView( const PropertyInfo* const* ppItems, size_t count ) noexcept
            : _pValues{ nullptr }
            , _ppItems{ ppItems }
            , _count{ count }
        {
        }

        size_t              size() const noexcept { return _count; }
        bool                empty() const noexcept { return _count == 0; }
        const PropertyInfo& operator[]( size_t index ) const noexcept
        {
            SW_CHECK_INDEX( index, _count );
            return _ppItems != nullptr ? *_ppItems[index] : _pValues[index];
        }
        Iterator begin() const noexcept { return _ppItems != nullptr ? Iterator{ nullptr, _ppItems } : Iterator{ _pValues, nullptr }; }
        Iterator end() const noexcept { return _ppItems != nullptr ? Iterator{ nullptr, _ppItems + _count } : Iterator{ _pValues + _count, nullptr }; }

    private:
        const PropertyInfo*        _pValues;
        const PropertyInfo* const* _ppItems;
        size_t                     _count;
    };

    // ── 리플렉션 인터페이스 표(`REFLECT_INTERFACE( I, _port )`) ────────────────────────
    // 언리얼 `UClass::Interfaces`(`FImplementedInterface`: 인터페이스 클래스 + 포인터 오프셋)와 같은 자리다. 다른 점은 다중 상속 대신 포트 멤버라는 것 —
    // "기반 하나" 규칙(CppStyle)을 지키고, 포트가 주인을 찾는 길도 오프셋 하나다(`getPortOwner`). 이름은 정규 FQN 이다 — 조상 표(`TypeCastHeader`)처럼
    // 포인터가 아니라 이름을 견줘 모듈을 다시 올려도 같은 칸이다. 이 헤더의 pch 밖 포함 상한(header-include-limits) 때문에 따로 떼지 않는다.
    /** @brief 표의 한 칸입니다. */
    struct TypeInterfaceEntry
    {
        hashed_string _interfaceName{}; ///< 인터페이스 형식의 정규 FQN(`TypeInfo::_fullyQualifiedName`)
        uint32        _portOffset{ 0 }; ///< 형식 시작에서 포트 멤버까지의 바이트

        bool operator==( const TypeInterfaceEntry& other ) const { return _interfaceName == other._interfaceName && _portOffset == other._portOffset; }
        bool operator!=( const TypeInterfaceEntry& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @struct TypeInterfaceTable
     * @brief 고정 칸(`constant::reflection::kMaxInterfaceCount`)의 인터페이스 표입니다. 할당이 없다.
     */
    struct TypeInterfaceTable
    {
        TypeInterfaceEntry _arrEntry[constant::reflection::kMaxInterfaceCount]{};
        uint32             _count{ 0 };

        /**
         * @brief 칸을 더합니다. 같은 인터페이스가 이미 있거나 칸이 찼으면 더하지 않고 false 입니다.
         * @details 생성 코드(자기 표)와 상속 병합(`TypeInfo::rebuildDerivedCaches`)이 부른다 — 거절은 등록 검사(`TypeRegistry::reportInterfaceProblems`)가 오류로 알린다.
         */
        [[nodiscard]] bool add( const hashed_string& interfaceName, uint32 portOffset )
        {
            if ( _count >= constant::reflection::kMaxInterfaceCount || find( interfaceName ) != nullptr )
                return false;
            _arrEntry[_count] = TypeInterfaceEntry{ interfaceName, portOffset };
            ++_count;
            return true;
        }
        /** @brief @p interfaceName 의 칸입니다. 없으면 nullptr 입니다. */
        const TypeInterfaceEntry* find( const hashed_string& interfaceName ) const
        {
            for ( uint32 index = 0; index < _count; ++index )
            {
                if ( _arrEntry[index]._interfaceName == interfaceName )
                    return &_arrEntry[index];
            }
            return nullptr;
        }
        bool                      empty() const { return _count == 0; }
        uint32                    size() const { return _count; }
        const TypeInterfaceEntry* begin() const { return _arrEntry; }
        const TypeInterfaceEntry* end() const { return _arrEntry + _count; }

        bool operator==( const TypeInterfaceTable& other ) const
        {
            if ( _count != other._count )
                return false;
            for ( uint32 index = 0; index < _count; ++index )
            {
                if ( _arrEntry[index] != other._arrEntry[index] )
                    return false;
            }
            return true;
        }
    };

    struct TypeInfo;

    /**
     * @struct TypeChain
     * @brief 자기부터 기반까지의 타입 사슬입니다(`TypeInfo::getTypeChain`). 부모 사슬을 따라가는 곳은 모두 이것만 쓴다 — 고리 · 깊이 상한을 한 곳에서 막는다.
     * @details 예전에는 걷는 곳마다 고리 방지를 따로 두었다(깊이 상한 · 방문 목록 · 아무것도 없음). 없는 걷기 하나(필드 이름 해시 검사)가 고리 사슬에서
     *          끝나지 않았다. 언리얼 `UStruct::GetSuperStruct` 사슬은 컴파일러가 고리를 막지만, 여기는 이름으로 잇는 사슬이라 데이터가 고리를 만들 수 있다.
     *          찾을 수 없는 부모에서 끝나고, 이미 담은 타입을 다시 만나면(고리) 그 앞에서 끝나며 `isLoop` 이 참이다. 상한(`kParentChainLimits`)에서도 끝난다.
     */
    struct TypeChain
    {
        const TypeInfo* _arrType[constant::reflection::kParentChainLimits._maxDepth]{}; ///< [0] 이 자기, 뒤로 갈수록 기반
        uint32          _count{ 0 };
        uint8           _bLoop{ SW_FALSE };   ///< 고리를 만나 끝났다
        uint8           _bCapped{ SW_FALSE }; ///< 깊이 상한에서 끝났다

        uint32          size() const { return _count; }
        bool            isLoop() const { return _bLoop != SW_FALSE; }
        const TypeInfo* operator[]( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _count );
            return _arrType[index];
        }
        const TypeInfo* const* begin() const { return _arrType; }
        const TypeInfo* const* end() const { return _arrType + _count; }
    };

    /**
     * @class TypeParentLink
     * @brief `TypeInfo` 가 한 번 찾아 둔 부모 포인터입니다. 읽고 쓰는 것은 `TypeInfo` 만이다(friend) — 밖에서 포인터를 따라 사슬을 손으로 걸으면 고리 방지가 빠진다.
     * @details 칸 자체는 `TypeInfo` 의 다른 칸처럼 공개로 둔다 — 칸마다 접근이 섞이면 표준 배치가 깨져 맨 앞 `_castHeader` 를 주소로 읽는 캐스트의 전제가
     *          흔들린다. 그래서 칸의 접근 대신 이 형식의 접근으로 막는다(포인터 하나라 크기 · 비용은 원자 포인터 그대로). 사슬은 `TypeInfo::getTypeChain` 한 곳이 걷는다.
     */
    class TypeParentLink
    {
    private:
        friend struct TypeInfo;

        atomic<const TypeInfo*> _pType{ nullptr };
    };

    /**
     * @class TypeInheritedPropertySlot
     * @brief 상속 병합 목록과 그 이름 맵의 발행된 판입니다(RCU). 읽고 쓰는 것은 `TypeInfo` 만이다(friend — `TypeParentLink` 와 같은 이유).
     * @details 쓰는 쪽(`TypeRegistry` 의 독점 잠금 안 `TypeInfo::rebuildDerivedCaches`)은 새 판을 다 지은 뒤 원자 포인터 하나로 바꿔 끼우고, 옛 판은 지우지 않고
     *          이 칸이 사는 동안(레지스트리 수명) 들고 있다 — 잠금 없이 판을 든 읽기(`getPropertiesWithBase` · `findPropertyInHierarchy`)가 끝까지 산 배열을 본다.
     *          예전에는 같은 벡터를 잠금 밖에서 비우고 다시 채워(`clearInheritedProperties` → `rebuildDerivedCaches`), 별칭 · 모듈 등록이 자손을 다시 잇는 동안
     *          다른 스레드의 읽기가 반쯤 찬 벡터를 보거나 "짓지 않았다" 로 멈췄다. 내용이 같은 판은 새로 두지 않아(`publish`) 옛 판은 실제로 바뀐 횟수만큼만 쌓인다.
     *          언리얼 `UStruct` 의 `PropertyLink` 는 링크 때만 바뀌고 GC 가 옛 것을 거두며, 여기는 그 거두기 대신 레지스트리 수명으로 둔다(에디터 메타데이터의 옛 판과 같은 규칙).
     */
    class TypeInheritedPropertySlot
    {
    public:
        /** @brief 발행되는 판 하나입니다. 발행 뒤에는 바뀌지 않는다. */
        struct Snapshot
        {
            vector<const PropertyInfo*>                       _listProperty;                ///< 기반부터, 파생이 같은 이름을 제자리에서 덮는다
            unordered_map<hashed_string, const PropertyInfo*> _mapNameToProperty;           ///< 이름과 별칭에서 항목으로. 뒤의 항목(파생)이 앞(기반)을 덮는다
            TypeInterfaceTable                                _interfaces;                  ///< 조상부터 합친 인터페이스 표(`REFLECT_INTERFACE`) — 찾기에 사슬 걷기가 없다
            vector<hashed_string>                             _listRegisteredComponentType; ///< 조상부터 자신까지 씬 레지스트리 목록을 가지는 형식의 FQN(`SW_REGISTERED_COMPONENT`)
        };

    private:
        friend struct TypeInfo;

        /** @brief 지금 판입니다. nullptr 이면 아직 짓지 않았거나 비웠다. */
        const Snapshot* load() const { return _pPublished.load( std::memory_order_acquire ); }
        /** @brief @p pSnapshot 을 발행합니다. 지금 판과 목록이 같으면 두지 않습니다(옛 판이 쌓이지 않게). 쓰는 쪽은 하나다(레지스트리 잠금 · 사본은 그 스레드). */
        void publish( unique_ptr<Snapshot> pSnapshot )
        {
            const Snapshot* const pCurrent     = _pPublished.load( std::memory_order_relaxed );
            const bool            bSameContent = pCurrent != nullptr && pCurrent->_listProperty == pSnapshot->_listProperty && pCurrent->_interfaces == pSnapshot->_interfaces &&
                                      pCurrent->_listRegisteredComponentType == pSnapshot->_listRegisteredComponentType;
            if ( bSameContent )
                return;
            _pPublished.store( pSnapshot.get(), std::memory_order_release );
            _listOwned.push_back( std::move( pSnapshot ) );
        }
        /** @brief 빈 판을 발행합니다(묘비의 답). 모든 칸이 함께 쓰는 정적 빈 판 하나라 묘비를 만들 때마다 판이 쌓이지 않는다. */
        void publishEmpty()
        {
            static const Snapshot s_emptySnapshot{};
            _pPublished.store( &s_emptySnapshot, std::memory_order_release );
        }
        /** @brief 발행을 거둡니다(다음 조회는 "짓지 않았다"). 판 자체는 지우지 않는다 — 든 읽기가 있을 수 있다. */
        void withdraw() { _pPublished.store( nullptr, std::memory_order_release ); }

    public:
        TypeInheritedPropertySlot() = default;
        /**
         * @brief @p other 의 발행 판을 넘겨받습니다. 이 칸이 들던 옛 판은 지우지 않고 계속 든다(RCU — 든 읽기가 있을 수 있다).
         * @details 빈 칸을 대입하면 `withdraw` 와 같다 — `TypeDerivedCache` 를 통째로 비우는 대입(`_derived = {}`)이 이 길을 탄다.
         */
        TypeInheritedPropertySlot& operator=( TypeInheritedPropertySlot&& other ) noexcept
        {
            if ( this == &other )
                return *this;
            _pPublished.store( other._pPublished.load( std::memory_order_relaxed ), std::memory_order_release );
            other._pPublished.store( nullptr, std::memory_order_release );
            for ( unique_ptr<Snapshot>& pSnapshot : other._listOwned )
            {
                _listOwned.push_back( std::move( pSnapshot ) );
            }
            other._listOwned.clear();
            return *this;
        }

    private:
        atomic<const Snapshot*>      _pPublished{ nullptr };
        vector<unique_ptr<Snapshot>> _listOwned; ///< 지금 판과 옛 판 — 이 칸이 사는 동안 산다
    };

    /**
     * @struct TypeDerivedCache
     * @brief `TypeInfo` 의 선언에서 파생된 캐시(상속 병합 목록, 자기 이름 맵, 부모 포인터, 판정)를 한 칸에 묶습니다.
     * @details 비우기는 `_derived = {}` 한 줄입니다(`TypeInfo::invalidateDerivedCaches`) — 칸마다 손으로 비우던 목록은 캐시를 더하고 비우기를 빠뜨리면
     *          대입된 타입이 이전 타입의 캐시로 답했다(이름 조회가 다른 오프셋). 새 캐시는 이 구조체에 기본값과 함께 두면 저절로 비워진다.
     *          원자 칸(`sw::reflected_atomic`)은 대입이 값을 옮기고, 상속 판 칸은 대입이 옛 판을 지우지 않는다(`TypeInheritedPropertySlot`).
     *          조상 테이블(`TypeInfo::_castHeader`)은 캐스트가 맨 앞 주소로 읽어 이 묶음 밖에 둔다.
     */
    struct TypeDerivedCache
    {
        /**
         * @brief 상속 병합 목록과 그 이름 맵의 발행된 판입니다 — 원소는 선언한 타입의 `_listProperty` 를 가리킨다(`PropertyListView`).
         * @details `TypeRegistry` 가 등록 · 해제 때 그 타입과 자손만 독점 잠금 안에서 새 판으로 바꾼다(`rebuildDerivedCaches`). 조회는 잠금 없이 판 하나를 읽는다
         *          (`TypeInheritedPropertySlot`) — `mutable` 지연 캐시가, 다음에는 잠금 밖 제자리 다시 짓기가 워커의 조회와 경합하던 자리다.
         */
        TypeInheritedPropertySlot                         _inheritedProperties;
        unordered_map<hashed_string, const PropertyInfo*> _mapNameToProperty;
        unordered_map<hashed_string, const FunctionInfo*> _mapNameToMethod;
        /**
         * @brief `_parentFQN` 을 한 번 찾아 둔 부모 `TypeInfo` 입니다. 없거나 아직 찾지 못했으면 nullptr 입니다.
         * @details `isDerivedFrom` 이 조상마다 `findType(_parentFQN)`(shared_mutex 잠금과 해시맵 조회)을 부르지 않도록,
         *          등록 배치가 끝날 때(`TypeRegistry::relinkAffectedLocked`) 한 번 찾아 둔다. 그러면 조상을 따라가는 비용은 포인터 역참조 몇 번이다.
         *
         *          레지스트리에 든 타입은 쓰기 쪽만 이 값을 바꾼다. 등록 · 별칭 · 해제가 바뀐 타입과 자손의 부모를 독점 잠금 안에서 이름으로 다시 찾아
         *          새 값으로 바로 바꾼다(`TypeRegistry::relinkAffectedLocked` — 비웠다가 잠금 밖에서 다시 찾던 틈이 없다). 그래서 읽기(`getParentType`)는
         *          레지스트리를 잠그지 않는다 — 예전에는 세대가 오를 때마다 부모가 미등록인 타입마다 `findType` 을 잠가, 별칭을 쉬지 않고 거는 쓰기와
         *          `getDerivedTypes` 가 잠금을 다투다 시한에 걸렸다. 레지스트리 밖 사본만 첫 조회가 이름으로 찾는다(여러 스레드가 같은 값을 써 relaxed 로 충분하다).
         */
        mutable TypeParentLink _parentLink;
        /**
         * @brief `_parentFQN` 을 이름으로 찾아 봤지만 찾지 못했던 때의 타입 테이블 세대입니다. 0 이면 아직 찾아 보지 않았습니다. 레지스트리 밖 사본만 씁니다.
         * @details 등록되지 않은 기반 타입은 이름만 적혀 있다. 부모를 물을 때마다(계층 프로퍼티 조회, 이름 따라가기, 기본값 체인 수집)
         *          레지스트리를 잠그고 다시 찾지 않도록, 세대가 같으면 결과도 같으므로 세대를 적어 두고 등록이나 해제로 세대가 바뀔 때만 다시 찾는다.
         */
        mutable atomic<uint32> _parentMissGeneration{ 0 };
        /**
         * @brief 판정(POD · 세이브 · 검증)과 "구했다" 표시의 비트(`TypeInfo::kDerived*`)입니다. `TypeInfo::computeDerivedFlags` 가 한 번에 구한다 — 조회는 읽기만 한다.
         * @details 레지스트리는 등록 · 별칭 · 해제 때 바뀐 타입의 상속 목록을 모두 다시 지은 뒤 같은 독점 잠금 안에서 판정을 구한다(`TypeRegistry::relinkAffectedLocked`)
         *          — 발행 전에 끝나 다른 스레드가 "구하지 않은" 타입을 보지 않는다. 검증 판정이 칸 타입의 상속 목록을 재귀로 읽어 모두 지은 뒤다.
         *          원자값인 까닭: 자손을 다시 이을 때 잠금 없이 읽는 스레드(`canConstruct` 등)와 겹쳐 쓴다 — 비트필드였을 때는 쓰기의 읽고-고쳐-쓰기가
         *          같은 바이트의 다른 비트를 옛 값으로 되돌릴 수 있었다. 레지스트리 밖 사본(테스트)은 `rebuildDerivedCaches` → `computeDerivedFlags` 를 직접 부른다.
         *          구하지 않은 채 물으면 멈춘다.
         */
        atomic<uint8> _derivedFlags{ 0 };
        /** @brief 저작 저장이 쓰는 칸의 상속 포함 배치 해시입니다. 판정과 함께 구하고 같은 "구했다" 비트로 발행한다(`TypeInfo::getSchemaLayoutHash`). */
        atomic<uint32> _schemaLayoutHash{ 0 };
        uint8          _bIsCacheBuilt{ SW_FALSE }; ///< 자기 이름 맵(`_mapNameToProperty` · `_mapNameToMethod`)을 지었다. 아니면 이름 조회는 선형으로 찾는다
    };

    struct TypeDesc;
    struct TypeInfo;

    /**
     * @brief 판정(`TypeInfo::computeDerivedFlags`)이 칸 타입을 이름으로 찾는 길입니다. 살아 있는 타입만 답합니다.
     * @details 레지스트리는 독점 잠금 안에서 잠그지 않는 조회를 준다(판정을 잠금 안에서 구해 발행 전에 끝낸다 — shared_mutex 는 재귀가 아니다).
     *          레지스트리 밖 사본은 공개 조회(`TypeRegistry::findType`)를 쓴다.
     */
    struct SW_API TypeResolver
    {
        const void* _pContext;
        const TypeInfo* ( *_pFind )( const void* pContext, const hashed_string& name );

        const TypeInfo* find( const hashed_string& name ) const { return _pFind( _pContext, name ); }
        /** @brief 두 이름이 같은 타입인지 봅니다(별칭 포함). 둘 다 찾으면 `_typeID` 로, 아니면 정규 이름(`_name`, 없으면 FQN, 못 찾으면 그 이름)으로 견준다. */
        bool isSameType( const hashed_string& name, const hashed_string& target ) const;
        /** @brief 이름이 반사 구조체(내장 값 타입이 아님)면 그 타입입니다. 빈 이름 · 모르는 이름 · 원시 타입은 nullptr 입니다. */
        const TypeInfo* findStructType( const hashed_string& name ) const;
    };

    /// @brief 등록된 타입의 정보입니다. FQN, 프로퍼티, 메서드, 생성 가능 여부를 담습니다.
    struct SW_API TypeInfo
    {
        /**
         * @brief 루트부터 자기까지의 이름(FQN 의 intern 인덱스) 을 깊이 순서로 적은 조상 테이블과 자기 깊이입니다. 맨 앞 멤버다 — `castTo` 가
         *        이 타입을 전방 선언만 보고 그 주소에서 읽는다(`TypeCastHeader::of`, TypeInfo.cpp 의 `static_assert` 가 지킨다).
         * @details 캐스트의 핫패스는 이 테이블만 본다. `테이블[pTarget 의 깊이] == pTarget 의 이름` 이면 파생 관계다.
         *          포인터가 아니라 이름을 비교하므로, 레지스트리 밖 사본(테스트 목이 손으로 만든 `StaticType()`)도 이름이 같으면 같은 타입으로 본다.
         *          이 규칙은 부모를 따라가는 `isSameTypeName` 과 같다. `_typeID` 를 쓰지 않는 이유도 그 사본이다. 사본은 자기 id 를 따로 가진다.
         *          등록이나 해제로 부모 체인이 바뀔 수 있으면 `TypeRegistry` 가 깊이를 `kAncestorDepthUnknown` 으로 비우고,
         *          등록 배치가 끝날 때(`relinkAffectedLocked`)나 첫 상속 검사가 테이블을 다시 만든다.
         *          레지스트리에 든 타입의 표는 쓰기 쪽만 짓는다 — `TypeRegistry` 가 독점 잠금 안에서(`relinkAffectedLocked`). 읽기는 잠금 없이 원자값만 본다.
         *          예전에는 첫 상속 검사(읽기)도 표를 지어, 등록이 비운 표를 읽기가 낡은 사슬로 다시 적을 수 있었다. 레지스트리 밖 사본만 첫 검사가 짓는다.
         */
        TypeCastHeader _castHeader;
        size_t         _size;
        /** @brief `$ctor` 로 placement new 한 인스턴스를 소멸시킵니다. 없으면 nullptr 입니다. */
        void ( *_destroyInstance )( void* ) = nullptr;
        /**
         * @brief 이 타입의 컴포넌트를 @p pOwner(`GameObject*`)에 붙여 만들고 그 `Component*` 를 돌려주는 함수입니다(`GameObject::addComponentForReflection<T>`). 만들 수 있는 컴포넌트 타입이 아니면 nullptr 입니다.
         * @details 언리얼의 `UClass` 가 리플렉션 정보와 생성 함수(`ClassConstructor`)를 함께 가지는 것과 같다. 이름으로 컴포넌트를 만드는 경로
         *          (`GameObjectManager::addComponentByName` 이고, 씬 로드, 프리팹 로드, 에디터가 쓴다)는 이 함수 하나를 본다.
         *          코드젠이 추상이 아닌 컴포넌트 타입마다 채운다. 모듈 코드를 가리키므로 모듈을 해제할 때(`clearContent`) 비우고,
         *          같은 FQN 을 다시 등록하면 새 이미지의 주소로 덮어쓴다.
         */
        void* ( *_addComponent )( void* pOwner ); // 불투명하다 — 리플렉션(1 층)은 Object 층(5 층)의 형식을 모른다. 부르는 쪽(Object 층)이 형을 되돌린다
        /** @brief `REFLECT( ReadValidate = fn )` 의 읽기 검사 함수입니다(배포에서도 돈다). 없으면 nullptr 입니다. 모듈 코드를 가리키므로 `clearContent` 가 비웁니다. */
        ReflectValidateFunction _pReadValidate;
        /**
         * @brief 레이아웃 스키마 테이블입니다(`Engine/Serialization/Layout/LayoutSerializer.h`). 코드젠이 모든 `REFLECT` 타입에 채우고, 적격이 아니면
         *        이유만 든 테이블입니다. 코드젠을 거치지 않은 타입(내장 스칼라)은 nullptr 입니다. 모듈 코드를 가리키므로 `clearContent` 가 비웁니다.
         */
        const LayoutSchemaBase* _pLayoutSchema;
        hashed_string           _name;
        hashed_string           _fullyQualifiedName;
        hashed_string           _parentFQN;
        hashed_string           _moduleName;
        vector<PropertyInfo>    _listProperty;
        vector<FunctionInfo>    _listMethod;
        vector<EventInfo>       _listEvent; ///< 이 타입이 선언한 이벤트다. 기반 타입의 이벤트는 `findEventInHierarchy` 가 따라 올라가며 찾는다
        /// @brief `REFLECT( RemovedField = … )` 로 적은 지운 필드 이름입니다. 옛 세이브에는 이 이름의 해시가 남아 있어 새 필드가 그 이름 · 해시를 쓰면 등록이 오류를 남긴다
        ///        (`TypeRegistry::reportFieldNameHashClashes`, 언리얼 CoreRedirects 의 지운 프로퍼티 기록과 같은 자리).
        vector<hashed_string> _listRemovedField;
        /**
         * @brief 개발 구성 칸입니다 — 혼자 적은 `PROPERTY( Transient )` · `PROPERTY( CustomState )` 멤버(생성 코드 `TypeDesc::withDevProperties`). 평범한 값이 아닌 멤버는
         *        이름 · 형식 글 · 자리만 든 칸이라 `getValuePointer<T>` 로만 읽는다(형식 검사 없음).
         * @details 병합 목록(`getPropertiesWithBase`)에 넣지 않는다. 직렬화 · 인스펙터 · 되돌리기 · 섞기 같은 칸 걷기는 배포와 같은 칸만 보고, 테스트 · 개발 코드의
         *          `requireProperty` 만 이 목록을 찾는다(사용자 결정 2026-12-20: 배포 성능 비용 없이 friend · getter 를 줄인다). 배포 구성은 생성 코드가 표를 내지 않아
         *          늘 비어 있다 — 분기는 생성 코드에만 둔다(린트 `dev-macros`).
         */
        vector<PropertyInfo> _listDevProperty;
        /**
         * @brief 개발 구성 메서드입니다 — `FUNCTION( DevOnly )` 를 단 메서드(비공개 포함, 생성 코드 `TypeDesc::withDevMethods`). 인자를 반사 형식으로 받지 않는 불투명 호출이다(`DevMethodDesc`).
         * @details `_listMethod` · `findMethod` 와 따로라 콘솔 · 이벤트 묶기 · 원격 호출 · 인스펙터가 보지 않고, 테스트 · 개발 코드의 `requireDevMethod` 만 찾는다. 배포 구성은 생성 코드가
         *          표를 내지 않아 늘 비어 있다(분기는 생성 코드에만 둔다, 린트 `dev-macros`).
         */
        vector<DevMethodInfo> _listDevMethod;
        /**
         * @brief 이 형식이 선언한 인터페이스 표입니다(`REFLECT_INTERFACE( I, _port )` 한 줄 = 한 칸, 생성 코드가 채운다). 조상까지 합친 표는 `getInterfacesWithBase`.
         * @details 직렬화하지 않는다 — 형식의 성질이다(언리얼 `UClass::Interfaces` 와 같은 자리).
         */
        TypeInterfaceTable               _ownInterfaces;
        ReflectMetadataBox<TypeMetadata> _metadata; ///< `REFLECT()` 에 적은 메타데이터(`PropertyMetadata.h`)
        /** @brief 선언에서 파생된 캐시 묶음입니다(`TypeDerivedCache`). 비우기는 `_derived = {}` 한 줄입니다. */
        TypeDerivedCache _derived;
        uint32           _typeID;
        /**
         * @brief 이 내용이 등록된 때의 타입 표 세대입니다(`TypeRegistry::registerClass` 가 적는다, 사본 · 미등록은 0).
         * @details 같은 FQN 을 다시 등록하면(핫 리로드) 주소는 그대로 두고 목록을 바꾸므로 이 값이 바뀐다 — 오래 든 프로퍼티 참조(`PropertyHandle`)가 낡았음을 안다.
         */
        uint32 _contentGeneration;
        /** @brief 켜진 `TypeDescFlag` 비트입니다. 서술자(`TypeDesc::_flags`)를 그대로 옮긴다. */
        uint32 _flags;
        /** @brief 인스턴스 정렬(`alignof`, 128 이하)입니다. `ReflectedInstance::create` 가 이 정렬로 블록을 잡는다(AVX 멤버 같은 큰 정렬을 어긋난 주소에 짓지 않게). */
        uint8                  _alignment;
        [[maybe_unused]] uint8 _reservedPadding[3];

        static constexpr uint8 kDerivedPODFastPath         = 1u << 0;
        static constexpr uint8 kDerivedHasSaveGameProperty = 1u << 1;
        static constexpr uint8 kDerivedHasValidator        = 1u << 2;
        static constexpr uint8 kDerivedFlagsBuilt          = 1u << 3; ///< 판정을 구했다. 상속 목록을 비우면 함께 내려간다
        static constexpr uint8 kDerivedHasRequiredProperty = 1u << 4;
        static constexpr uint8 kDerivedHasReadValidator    = 1u << 5;

        /** @brief 비어 있는 TypeInfo 를 만듭니다. */
        TypeInfo() noexcept;
        /** @brief 생성 코드의 서술자(`TypeDesc`)로 짓습니다. 프로퍼티 · 메서드 · 이벤트 목록의 할당은 각각 한 번이다. 호출 함수가 없는 메서드 줄(기본 생성할 수 없는 타입의 파서 생성자)은 뺀다. */
        explicit TypeInfo( const TypeDesc& desc );
        /// @brief 몸은 TypeInfo.cpp 에 둔다 — 인라인이면 쓰는 단위마다 벡터 · 맵 · 메타데이터 상자의 소멸 사슬이 펼쳐진다(언리얼 `UClass` 소멸자도 밖에 있다).
        ~TypeInfo();
        TypeInfo( const TypeInfo& other );
        TypeInfo( TypeInfo&& other ) noexcept;
        TypeInfo& operator=( const TypeInfo& other );
        TypeInfo& operator=( TypeInfo&& other ) noexcept;

        /** @brief 커스텀 메타데이터 태그를 조회합니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;

        /** @brief 카테고리를 반환합니다. */
        string_view getCategory() const noexcept;
        /** @brief 표시 이름을 반환합니다. DisplayName 메타가 없으면 C++ 타입 이름을 반환합니다. */
        const utf8* getDisplayName() const noexcept;
        /** @brief 툴팁 문자열을 반환합니다. */
        string_view getTooltip() const noexcept;
        /** @brief "Add Component" 메뉴에서 숨겨야 하는지 여부를 반환합니다. */
        bool isHiddenInMenu() const noexcept;

        /** @brief 팩토리나 `$ctor` 로 인스턴스를 만들 수 있으면 true 입니다. */
        bool canConstruct() const noexcept { return hasFlag( TypeDescFlag::kAbstract | TypeDescFlag::kStatic | TypeDescFlag::kPrimitive ) == false; }

        /** @brief @p flag(`TypeDescFlag` 비트를 OR 한 값)의 비트가 하나라도 켜졌으면 true 입니다. */
        bool hasFlag( const uint32 flag ) const noexcept { return ( _flags & flag ) != 0; }

        /** @brief REFLECT 없이 등록된 내장 타입(int32, float32, …)이면 true 입니다. */
        bool isPrimitive() const noexcept { return hasFlag( TypeDescFlag::kPrimitive ); }

        /**
         * @brief 저작 저장이 쓰는 칸(`PropertyMetadata::isAuthored`)의 상속 포함 배치 해시입니다(`computeDerivedFlags` 가 구한 값). 이름 · 형식(컨테이너면 원소 · 키까지)의 차례가 같으면 같다.
         * @details 쿠킹 상태의 태그 없는 바이너리(`BinarySerializer` 의 배치 스트림, 저작 목적만)가 쓴 빌드와 읽는 빌드의 배치가 같은지 이것으로 본다. 저작 저장이 쓰지 않는 칸과
         *          세이브 · 복제 역할은 배치에 들지 않아 바꿔도 쿠킹본이 낡지 않는다. 형식 이름은 이름 공간 한정 · 공백을 뺀 철자로 접는다 — 대상마다(libclang 판 · 별칭) 다를 수 있는
         *          철자가 같은 배치를 가르지 않는다. 글에서 나와 실행마다 같다.
         */
        uint32 getSchemaLayoutHash() const;
        /**
         * @brief 상속한 기반까지 포함해 `SaveGame` 프로퍼티가 하나라도 있으면 true 입니다. 세이브 직렬화가 그 프로퍼티만 쓰는 타입(옵트인)인지 나타냅니다.
         * @details 상속 목록 캐시와 함께 비우고 다시 구한다(`clearInheritedProperties` → `computeDerivedFlags`).
         */
        bool hasSaveGameProperty() const;
        /** @brief 검증 함수 유무입니다(`ReflectionValidation::hasValidator` 가 읽는다). */
        bool hasValidator() const;
        /** @brief 읽기 검사 함수(`REFLECT( ReadValidate )`, 값으로 든 구조체 포함) 유무입니다(`ReflectionValidation::validateRead` 가 읽는다). */
        bool hasReadValidator() const;
        /** @brief 상속한 기반까지 포함해 필수 칸(`PROPERTY( Required )`)이 하나라도 있으면 true 입니다. 시작 때의 필수 칸 검사(`ObjectValidation::reportEmptyRequired`)가 칸을 훑기 전에 본다. */
        bool hasRequiredProperty() const;
        /**
         * @brief 판정(POD · 세이브 · 검증)을 지금의 상속 목록으로 구합니다. `rebuildDerivedCaches` 뒤에 부르고, 칸 타입의 목록도 지어져 있어야 합니다.
         * @details 레지스트리가 독점 잠금 안에서 바뀐 타입마다 잠그지 않는 조회(@p resolver)로 부른다. 레지스트리 밖 사본은 인자 없는 쪽(공개 조회)을 직접 부른다.
         */
        void computeDerivedFlags( const TypeResolver& resolver );
        void computeDerivedFlags();
        /** @brief 판정을 구했는지입니다(`computeDerivedFlags`). 레지스트리에 든 살아 있는 타입은 늘 true 입니다. */
        bool hasDerivedFlags() const { return ( _derived._derivedFlags.load( std::memory_order_acquire ) & kDerivedFlagsBuilt ) != 0; }
        /** @brief 이 타입이 targetFqn 이거나 그 파생이면 true 입니다. 부모가 등록되지 않았어도 `_parentFQN` 이 같으면 true 입니다. */
        bool isDerivedFrom( const hashed_string& targetFqn ) const;
        /**
         * @brief 이 타입이 pTarget 이거나 그 파생이면 true 입니다. 인라인 함수이며, 조상 테이블이 있으면 로드 두 번과 비교 한 번으로 끝납니다.
         * @details 캐스트의 핫패스라 DLL 경계를 넘지 않는다. 양쪽 모두 테이블이 있으면 `테이블[pTarget 의 깊이] == pTarget 의 이름` 으로 끝난다.
         *          테이블이 아직 없거나 만들 수 없는 쪽은 `isDerivedFromSlow` 가 테이블을 만들거나 부모 포인터를 따라간다.
         *          레지스트리 밖 사본(테스트 목의 `StaticType()`)도 이름이 같으면 같은 타입으로 본다.
         *          pTarget 이 nullptr 이면 false 다.
         */
        bool isDerivedFrom( const TypeInfo* pTarget ) const
        {
            if ( pTarget == nullptr )
                return false;
            if ( pTarget == this )
                return true;
            bool bDerived = false;
            return _castHeader.tryCompare( pTarget->_castHeader, bDerived ) ? bDerived : isDerivedFromSlow( pTarget );
        }
        /** @brief 조상 테이블이 없을 때의 경로입니다. 레지스트리 밖 사본은 만들어서 답하고, 아니면 부모 포인터를 따라갑니다. */
        bool isDerivedFromSlow( const TypeInfo* pTarget ) const;
        /** @brief 레지스트리가 찾은 부모로 부모 포인터를 바꿉니다. `TypeRegistry` 가 독점 잠금 안에서만 부릅니다(`relinkAffectedLocked`). 자기 자신은 nullptr 로 둡니다. */
        void linkParentType( const TypeInfo* pParent ) const
        {
            _derived._parentLink._pType.store( pParent != this ? pParent : nullptr, std::memory_order_release ); // 읽기가 잠금 없이 부모의 칸을 따라간다
            _derived._parentMissGeneration.store( 0, std::memory_order_relaxed );
        }
        /** @brief 레지스트리가 가진 타입이면 true 입니다(`registerClass` 가 내용 세대를 적는다). 사본 · 미등록은 0 이라 false 입니다. */
        bool isRegistryOwned() const { return _contentGeneration != 0; }
        /** @brief 부모 포인터와 "찾지 못했다"는 기록을 비웁니다. 해제 뒤에는 부모가 사라졌을 수 있으므로 `TypeRegistry` 가 부릅니다. */
        void clearParentType() const
        {
            _derived._parentLink._pType.store( nullptr, std::memory_order_relaxed );
            _derived._parentMissGeneration.store( 0, std::memory_order_relaxed );
        }

        /**
         * @brief 부모 포인터를 따라 조상 테이블을 만듭니다. 체인을 모두 찾았고 테이블 깊이 안에 들어오면 true 입니다.
         * @details 이름이 없거나, 순환이거나, 테이블보다 깊으면 `kAncestorDepthNone` 을 적고 false 를 반환한다. 그 타입은 다음
         *          등록이나 해제까지 부모 포인터를 따라가서 답한다. 찾을 수 없는 부모(REFLECT 가 아닌 기반이나 아직 로드되지 않은
         *          모듈)는 체인의 끝으로 본다. 그 부모가 등록되는 순간 `registerClass` 가 테이블을 비운다.
         *          레지스트리에 든 타입은 `TypeRegistry` 가 독점 잠금 안에서만 부른다(쓰는 쪽이 하나다). 레지스트리 밖 사본은 첫 상속 검사가 부른다.
         */
        bool computeAncestorDisplay() const;
        /** @brief 조상 테이블을 비웁니다. 체인이 바뀔 수 있는 등록과 해제 뒤에 `TypeRegistry` 가 부릅니다. */
        void clearAncestorDisplay() const
        {
            _castHeader._ancestorDepth.store( constant::reflection::kAncestorDepthUnknown, std::memory_order_relaxed );
        }
        /**
         * @brief 부모에게서 물려받은 캐시(상속 포함 목록 · 그 이름 맵의 발행, POD · 세이브 · 검증 판정)를 거둡니다. 다시 지을 때까지 상속 목록을 물으면 멈춥니다.
         * @details 자기 내용이 바뀌는 대입 · 묘비만 부른다. 자손을 다시 잇는 일(`TypeRegistry::relinkAffectedLocked`)은 거두지 않고 새 판으로 바로 바꾼다 — 거둔 틈에 다른
         *          스레드의 조회가 멈췄다. 옛 판은 지우지 않는다(`TypeInheritedPropertySlot`).
         */
        void clearInheritedProperties();
        /**
         * @brief 선언에서 파생된 캐시(이름 맵, 상속 포함 목록, 부모 포인터, 조상 테이블, POD 판정)를 모두 비웁니다.
         * @details 복사 대입과 이동 대입이 함께 쓴다. 파생 캐시는 `_derived` 한 칸이라 `_derived = {}` 로 모두 비워진다 — 새 캐시는 `TypeDerivedCache` 에 둔다
         *          (예전의 손 목록은 빠뜨리면 대입된 타입이 이전 타입의 캐시로 답했다). 조상 테이블만 맨 앞 `_castHeader` 에 있어 따로 비운다.
         */
        void invalidateDerivedCaches();
        /**
         * @brief 자기 이름 맵(아직 없을 때만)을 짓고, 상속 병합 목록 · 그 이름 맵을 지금의 부모 사슬로 새 판으로 지어 발행합니다.
         * @details 레지스트리에 든 타입은 `TypeRegistry` 가 독점 잠금 안에서 부른다(`relinkAffectedLocked` — 사슬 걷기는 레지스트리 타입에서 잠그지 않는다). 레지스트리를
         *          다시 잠그거나 로그를 남기지 않는다. 사슬의 단계마다 자기 선언 목록만 접어 넣으므로(부모의 병합 목록을 읽지 않는다) 같은 배치에서 부모가 아직
         *          다시 지어지지 않았어도 답이 같다. 사슬이 순환하면(`_parentFQN` 이 자손을 가리키는 핫 리로드) 자기 목록만 둔다 — 오류 로그는 잠금 밖
         *          `TypeRegistry::rebuildAffected` 가 남긴다. 판정(POD · 세이브 · 검증)은 부르는 쪽이 이어서 구한다.
         */
        void rebuildDerivedCaches();
        /** @brief 레지스트리에 살아 있으면 true 입니다. 모듈을 해제하면 내려가고 다시 등록하면 올라갑니다. 사본은 항상 true 입니다. */
        bool isAlive() const { return _castHeader.isAlive(); }
        /** @brief 짧은 이름이 있으면 그것, 없으면 FQN 입니다. 별칭 · 와이어 이름 표가 이 타입을 부르는 이름이다. */
        const hashed_string& getCanonicalName() const { return _name.empty() ? _fullyQualifiedName : _name; }
        /**
         * @brief 묘비로 남길 때 모듈이 가지고 있던 내용을 비웁니다. 이름, id, 모듈만 남습니다.
         * @details 프로퍼티와 메서드 목록은 그 모듈의 코드(델리게이트, `$ctor`, 소멸 함수)를 가리킨다. 모듈이 언로드된 뒤에
         *          이 목록을 파괴하면(재등록 대입이나 레지스트리 소멸) 사라진 코드를 부른다. 그래서 해제 시점에,
         *          모듈이 아직 살아 있을 때 여기서 비운다.
         */
        void clearContent();

        /**
         * @brief 자신과 상속한 기반의 프로퍼티입니다(단일 부모 체인). 원소는 선언한 타입의 것입니다(`PropertyListView`).
         * @details 자식의 이름이 부모를 제자리에서 덮어쓴다. 단일 상속에서만 안전하다. 부모가 있는 타입은 `rebuildDerivedCaches` 가 지은 뒤에만 부를 수 있다 —
         *          레지스트리에 든 타입은 등록이 짓는다. 짓지 않은 사본(레지스트리 밖에서 손으로 만든 파생 타입)에 부르면 조용히 자기 목록만 주지 않고 멈춘다.
         */
        PropertyListView getPropertiesWithBase() const;
        /**
         * @brief 조상까지 합친 인터페이스 표입니다(기반 먼저). 부모가 없으면 자기 표(`_ownInterfaces`)입니다.
         * @details 부모가 있는 형식은 `rebuildDerivedCaches` 가 지은 판에서 읽는다. 판이 없는 레지스트리 밖 사본은 자기 표다(상속한 표를 지은 적이 없다).
         */
        const TypeInterfaceTable& getInterfacesWithBase() const;
        /**
         * @brief 조상부터 자신까지 씬 레지스트리 목록을 가지는 형식(`SW_REGISTERED_COMPONENT`)의 FQN 입니다 — 이 형식의 인스턴스가 오르는 목록들이다.
         * @details `ComponentRegistry::addComponent` 가 등록마다 읽는다(지어 둔 판 하나 — 사슬을 걷지 않는다).
         */
        const vector<hashed_string>& getRegisteredComponentTypes() const;
        /**
         * @brief 이름이나 별칭이 @p nameText 와 같은 이름인 프로퍼티를 상속 포함으로 찾습니다(`PropertyInfo::matchesNameText`). 없으면 nullptr 입니다.
         * @details XML · JSON 의 태그 · 속성 이름을 프로퍼티에 맞출 때 씁니다. `findProperty( hashed_string )` 처럼 대소문자를 무시하고, 철자가 갈렸으면 경고를 남깁니다.
         */
        const PropertyInfo* findPropertyByNameText( string_view nameText ) const;

        /** @brief 이름이나 별칭으로 프로퍼티를 찾습니다. 맵을 짓지 않은 사본은 선형으로 찾습니다(같은 답, 읽기만 한다). */
        const PropertyInfo* findProperty( const hashed_string& propertyNameOrAlias ) const
        {
            if ( _derived._bIsCacheBuilt == SW_FALSE || _listProperty.size() <= constant::reflection::kLinearSearchThreshold )
            {
                return VectorUtil::findIf( _listProperty, [&]( const PropertyInfo& propertyInfo )
                { return propertyInfo.matchesName( propertyNameOrAlias ); } );
            }

            auto it = _derived._mapNameToProperty.find( propertyNameOrAlias );
            return it != _derived._mapNameToProperty.end() ? it->second : nullptr;
        }

        /** @brief 이름으로 메서드를 찾습니다. 맵을 짓지 않은 사본은 선형으로 찾습니다. */
        const FunctionInfo* findMethod( const hashed_string& methodName ) const
        {
            if ( _derived._bIsCacheBuilt == SW_FALSE || _listMethod.size() <= constant::reflection::kLinearSearchThreshold )
                return VectorUtil::findBy<&FunctionInfo::_hashName>( _listMethod, methodName );

            auto it = _derived._mapNameToMethod.find( methodName );
            return it != _derived._mapNameToMethod.end() ? it->second : nullptr;
        }

        /**
         * @brief 현재 클래스와 부모 상속 체인에서 프로퍼티를 찾습니다. 계층 병합 목록과 함께 만든 맵 하나로 찾습니다.
         * @details `getPropertiesWithBase()` 가 만들어 둔 맵을 한 번 조회한다. 파생 타입이 기반과 같은 이름을 다시 적으면 파생 타입이 이긴다(병합 규칙과 같다).
         */
        const PropertyInfo* findPropertyInHierarchy( const hashed_string& propertyNameOrAlias ) const;
        /**
         * @brief 코드가 이름을 적어 읽는 프로퍼티입니다(`findPropertyInHierarchy`, 개발 구성은 없으면 사슬의 `_listDevProperty` 도 찾는다). 없으면 치명 오류로 멈춘다.
         * @details 도구가 런타임 형식의 private PROPERTY 를 getter 없이 읽고 쓸 때 쓴다(베이커 · 에디터, 언리얼 `FindFProperty` + check). 이름이 틀리면 데이터 문제가 아니라 코드 결함이라 폴백하지 않는다.
         */
        const PropertyInfo& requireProperty( const hashed_string& propertyNameOrAlias ) const;
        /**
         * @brief 코드가 이름을 적어 부르는 개발 메서드입니다(`FUNCTION( DevOnly )`, 자기부터 기반으로 올라가며 찾는다 — 파생이 이긴다). 이름이 없거나 서명 키(`DevMethodSignature<…>::kKey`)가 다르면 치명 오류로 멈춘다.
         * @details 테스트가 비공개 함수를 부르는 길이다(`test::ReflectedMethod`). 키가 다르면 인자 주소를 엉뚱한 형식으로 읽게 되므로 폴백하지 않는다.
         */
        const DevMethodInfo& requireDevMethod( const hashed_string& methodName, uint64 signatureKey ) const;

        /**
         * @brief 프로퍼티를 순회합니다. bIncludeBase 가 true 이면 상속 체인을 포함합니다.
         * @details 직렬화는 true 를 써야 합니다. 기본값 false 로 부르면 **상속된 PROPERTY 를 저장도 로드도 하지
         *          않는다.** 컴포넌트에서는 그것이 곧 `SceneComponent` 의 트랜스폼이라, 씬, 프리팹, Undo 스냅샷에서
         *          메시, 스프라이트, 카메라의 위치가 사라진다.
         *          `getPropertiesWithBase()` 는 기반 타입 먼저, 파생 타입이 같은 이름을 덮어쓰는 순서로
         *          평탄화하고 캐시하므로 중복으로 방출하지 않는다.
         * @note 상속 체인을 부르는 쪽이 직접 순회하는 코드(`ReflectionDocWriter` 가 타입마다 제 칸만 적는다)는
         *       false 가 맞다. true 를 주면 같은 칸을 단계마다 거듭 돈다.
         */
        template <typename Func>
        void forEachProperty( Func&& func, bool bIncludeBase = false ) const
        {
            if ( bIncludeBase == false )
            {
                for ( const PropertyInfo& propertyInfo : _listProperty )
                {
                    func( propertyInfo );
                }
            }
            else
            {
                for ( const PropertyInfo& propertyInfo : getPropertiesWithBase() )
                {
                    func( propertyInfo );
                }
            }
        }

        /** @brief 메서드를 순회합니다. */
        template <typename Func>
        void forEachMethod( Func&& func ) const
        {
            for ( const FunctionInfo& method : _listMethod )
            {
                func( method );
            }
        }

        /** @brief 기반부터 파생 순서로 메서드를 순회합니다. 파생이 같은 찾는 이름(`_hashName`)을 다시 선언한 기반 메서드는 건너뜁니다(`findMethodInHierarchy` 와 같은 우선). */
        template <typename Func>
        void forEachMethodWithBase( Func&& func ) const
        {
            const TypeChain chain = getTypeChain();
            for ( uint32 depth = chain.size(); depth > 0; --depth )
            {
                for ( const FunctionInfo& method : chain[depth - 1]->_listMethod )
                {
                    if ( findMethodInHierarchy( method._hashName ) == &method )
                        func( method );
                }
            }
        }

        /** @brief 이 타입이 선언한 이벤트를 이름으로 찾습니다. */
        const EventInfo* findEvent( const hashed_string& eventName ) const
        {
            return VectorUtil::findBy<&EventInfo::_name>( _listEvent, eventName );
        }

        /** @brief 자기부터 기반으로 올라가며 이벤트를 이름으로 찾습니다. 파생 타입이 우선합니다. */
        const EventInfo* findEventInHierarchy( const hashed_string& eventName ) const;
        /** @brief 자기부터 기반으로 올라가며 메서드를 이름으로 찾습니다. 파생 타입이 우선합니다. */
        const FunctionInfo* findMethodInHierarchy( const hashed_string& methodName ) const;

        /** @brief 기반부터 파생 순서로 이벤트를 순회합니다. */
        template <typename Func>
        void forEachEventWithBase( Func&& func ) const
        {
            const TypeChain chain = getTypeChain();
            for ( uint32 depth = chain.size(); depth > 0; --depth )
            {
                for ( const EventInfo& event : chain[depth - 1]->_listEvent )
                {
                    func( event );
                }
            }
        }

        /** @brief 자기부터 기반까지의 사슬입니다(`TypeChain`). 부모 사슬을 걷는 곳은 모두 이것을 쓴다(부모 한 단계는 `getTypeChain()[1]`). */
        TypeChain getTypeChain() const;

    private:
        /**
         * @brief 부모 TypeInfo 입니다. 부모가 없거나 등록되지 않았으면 nullptr 입니다. 레지스트리에 든 타입은 잠그지 않고 링크만 읽고,
         *        레지스트리 밖 사본만 찾아 둔 것이 없을 때 이름으로 찾아 기록합니다.
         * @details 비공개다 — 밖에서 `p = p->getParentType()` 으로 손으로 걸으면 고리 방지가 빠진다(고리 사슬에서 끝나지 않았다). 사슬은 `getTypeChain` 한 곳이 걷는다.
         */
        const TypeInfo* getParentType() const;
        /** @brief 지금 발행된 상속 판입니다(부모가 있는 타입만). 짓지 않았으면 멈춘다 — 목록과 맵을 같은 판에서 읽도록 한 번만 부른다. */
        const TypeInheritedPropertySlot::Snapshot& loadInheritedProperties() const;
        /** @brief 파생 판정 깃발입니다. 아직 구하지 않았으면 단언으로 멈춘다(판정 접근자 여섯의 공통 앞부분). */
        uint8 loadBuiltDerivedFlags() const;
        /** @brief 선언 멤버(파생 캐시 · 조상 표 · 내용 세대 밖)를 @p source 에서 가져오고 파생 캐시를 비웁니다. 복사 · 이동 대입이 함께 쓴다(값 범주대로 목록을 복사하거나 옮긴다). */
        template <typename TSource>
        void assignDeclared( TSource&& source );
    };

} // namespace sw
