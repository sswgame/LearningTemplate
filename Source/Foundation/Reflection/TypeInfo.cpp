#include "pch.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeRegistry.h"

/**
 * @file TypeInfo.cpp
 * @brief 형식의 리플렉션 정보 — 부모 · 조상 · 상속 프로퍼티 캐시입니다.
 */
namespace sw
{
    namespace
    {
        struct TypeInfoInternal
        {
            /** @brief @p prop 의 이름과 별칭을 @p inoutMap 에 넣습니다. 같은 이름이면 나중 것(파생)이 덮는다. */
            template <typename TMap>
            static void addPropertyNames( TMap& inoutMap, const PropertyInfo& prop )
            {
                inoutMap[prop._name] = &prop;
                for ( const hashed_string& alias : prop._listAlias )
                {
                    if ( alias.empty() == false )
                        inoutMap[alias] = &prop;
                }
            }

            /** @brief 조상 테이블에 적는 이름입니다. 정규 이름의 intern 인덱스이고, 없으면 짧은 이름의 인덱스입니다. 둘 다 없으면 None 입니다. */
            static uint32 getCanonicalNameIndex( const TypeInfo& type )
            {
                constexpr hashed_string::PredefinedNameType kNone = hashed_string::PredefinedNameType::NameType_None;
                return type._fullyQualifiedName.isPredefinedType( kNone ) ? type._name.getIndex() : type._fullyQualifiedName.getIndex();
            }

            /**
             * @brief 두 TypeInfo 가 같은 타입을 말하는지 판단합니다. 포인터가 달라도 이름이 같으면 같은 타입입니다.
             * @details 레지스트리는 정규 이름 하나당 항목 하나지만, 레지스트리 밖에 사본이 있을 수 있다
             *          (테스트 목의 손으로 만든 `StaticType()` 이 자기 사본을 반환한다). 포인터를 따라가다가
             *          그 사본을 만나면 이름으로 한 번 더 본다. intern 인덱스 정수 비교 한 번이다.
             */
            static bool isSameTypeName( const TypeInfo& lhs, const TypeInfo& rhs )
            {
                // 단계마다 부르는 곳이라 intern 테이블은 만지지 않는다. `empty()` 는 길이를 보려고 테이블을
                // 읽는다(단계당 캐시 라인 둘). 인덱스가 None 이 아니면 이름이 있는 것으로 보고, 인덱스가
                // 같을 때(체인이 끝나는 적중)만 빈 이름을 걸러 낸다.
                constexpr hashed_string::PredefinedNameType kNone = hashed_string::PredefinedNameType::NameType_None;
                if ( lhs._fullyQualifiedName.isPredefinedType( kNone ) == false )
                    return lhs._fullyQualifiedName == rhs._fullyQualifiedName && lhs._fullyQualifiedName.empty() == false;
                return lhs._name.isPredefinedType( kNone ) == false && lhs._name == rhs._name && lhs._name.empty() == false;
            }

            /**
             * @brief 형식 이름의 해시입니다. 이름 공간 한정(`sw::editor::`)과 공백은 접지 않습니다.
             * @details 파서가 적는 철자는 libclang 판과 소스의 적은 꼴(한정했는지)에 따라 다를 수 있다. 쿠킹본은 대상(Windows · Linux · Android · 웹)이 나눠 쓰므로 같은 형식이
             *          철자 때문에 갈리면 안 된다. 다른 이름 공간의 같은 이름은 같은 해시다 — 구조체 값은 제 배치 해시를 따로 싣고 열거형은 이름으로 실어 어긋나면 거기서 드러난다.
             */
            static uint64 computeTypeNameHash( const hashed_string& typeName )
            {
                const string_view text = typeName.view();
                Hasher            hasher;
                size_t            from = 0;
                while ( from < text.size() )
                {
                    size_t to = from;
                    while ( to < text.size() && CharUtil::isIdentifierChar( text[to] ) )
                    {
                        ++to;
                    }
                    const bool bIdentifier = to > from;
                    const bool bQualifier  = bIdentifier && text.substr( to, 2 ) == "::";
                    if ( bIdentifier == false )
                        ++to;
                    const bool bSkipped = bQualifier || text[from] == ':' || text[from] == ' ';
                    if ( bSkipped == false )
                        hasher.add( text.substr( from, to - from ), TextCase::Exact );
                    from = to;
                }
                return hasher.finish();
            }

            /** @brief 칸 하나의 배치 해시입니다 — 이름과 형식이고, 컨테이너면 원소 · 키 형식과 안쪽 단계까지입니다(`getSchemaLayoutHash`). */
            static uint64 computePropertyLayoutHash( const PropertyInfo& prop )
            {
                Hasher hasher;
                hasher.add( prop.getNameHash() ).add( computeTypeNameHash( prop._typeName ) );
                for ( const NestedContainerInfo& level : prop._container.getLevels() )
                {
                    hasher.add( computeTypeNameHash( level._elementTypeName ) ).add( computeTypeNameHash( level._keyTypeName ) );
                }
                return hasher.finish();
            }
        };
    } // namespace

    TypeInfo::TypeInfo( const TypeDesc& desc )
        : TypeInfo()
    {
        _name                     = hashed_string( desc._pName );
        _fullyQualifiedName       = hashed_string( desc._pFullyQualifiedName );
        _parentFullyQualifiedName = hashed_string( desc._pParentFullyQualifiedName );
        _moduleName               = hashed_string( desc._pModuleName );
        _size                     = desc._size;
        _alignment                = static_cast<uint8>( desc._alignment );
        _destroyInstance          = desc._pDestroyInstance;
        _addComponent             = desc._pAddComponent;
        _pReadValidate            = desc._pReadValidate;
        _pLayoutSchema            = desc._pLayoutSchema;
        _pValueOps                = desc._pValueOps;
        _flags                    = desc._flags;

        // 판을 적지 않은 타입은 메타데이터 공유 기본값을 쓴다(힙 없음).
        if ( desc._version != 0 )
            _metadata.edit()._version = desc._version;

        for ( uint32 index = 0; index < desc._interfaceCount; ++index )
        {
            (void)_ownInterfaces.add( hashed_string( desc._pInterface[index]._pInterfaceFullyQualifiedName ), desc._pInterface[index]._portOffset ); // 겹침 · 넘침은 등록 검사가 오류로 알린다
        }
        for ( uint32 index = 0; index < desc._removedFieldCount; ++index )
        {
            _listRemovedProperty.push_back( hashed_string( desc._ppRemovedField[index] ) );
        }
        _listProperty.reserve( desc._propertyCount );
        for ( uint32 index = 0; index < desc._propertyCount; ++index )
        {
            _listProperty.emplace_back( desc._pProperty[index] );
        }
        _listDevProperty.reserve( desc._devPropertyCount );
        for ( uint32 index = 0; index < desc._devPropertyCount; ++index )
        {
            _listDevProperty.emplace_back( desc._pDevProperty[index] );
        }
        _listDevMethod.reserve( desc._devMethodCount );
        for ( uint32 index = 0; index < desc._devMethodCount; ++index )
        {
            const TypeDesc::DevMethodDesc& method = desc._pDevMethod[index];
            _listDevMethod.push_back( DevMethodInfo{ hashed_string( method._pName ), method._signatureKey, method._pInvoke } );
        }
        _listEvent.reserve( desc._eventCount );
        for ( uint32 index = 0; index < desc._eventCount; ++index )
        {
            _listEvent.emplace_back( desc._pEvent[index] );
        }
        _listMethod.reserve( desc._methodCount );
        for ( uint32 index = 0; index < desc._methodCount; ++index )
        {
            const FunctionDesc& method = desc._pMethod[index];
            if ( method._pInvoke != nullptr || method._pConstruct != nullptr )
                _listMethod.emplace_back( method );
        }
    }

    const string* TypeInfo::findCustomMeta( const hashed_string& key ) const noexcept
    {
        return _metadata->getEditor().findCustomMeta( key );
    }

    string_view TypeInfo::getCategory() const noexcept
    {
        return _metadata->getEditor()._category;
    }

    const utf8* TypeInfo::getDisplayName() const noexcept
    {
        const string& displayName = _metadata->getEditor()._displayName;
        return displayName.empty() ? _name.c_str() : displayName.c_str();
    }

    string_view TypeInfo::getTooltip() const noexcept
    {
        return _metadata->getEditor()._tooltip;
    }

    bool TypeInfo::isHiddenInMenu() const noexcept
    {
        return _metadata->getEditor()._bHideInMenu != SW_FALSE;
    }

    bool TypeResolver::isSameType( const hashed_string& name, const hashed_string& target ) const
    {
        const auto canonicalName = []( const TypeInfo* pType, const hashed_string& typeName )
        {
            if ( pType == nullptr )
                return typeName;
            return pType->getCanonicalName();
        };
        const TypeInfo* pLhs = find( name );
        const TypeInfo* pRhs = find( target );
        if ( pLhs != nullptr && pRhs != nullptr )
            return pLhs->_typeID == pRhs->_typeID;
        return canonicalName( pLhs, name ) == canonicalName( pRhs, target );
    }

    const TypeInfo* TypeResolver::findStructType( const hashed_string& name ) const
    {
        if ( name.empty() )
            return nullptr;
        const TypeInfo* pType = find( name );
        return pType != nullptr && pType->isStruct() ? pType : nullptr;
    }

    TypeInfo::TypeInfo() noexcept
        : _size{ 0 }
        , _destroyInstance{ nullptr }
        , _addComponent{ nullptr }
        , _pReadValidate{ nullptr }
        , _pLayoutSchema{ nullptr }
        , _pValueOps{ nullptr }
        , _name{}
        , _fullyQualifiedName{}
        , _parentFullyQualifiedName{}
        , _moduleName{}
        , _listProperty{}
        , _listMethod{}
        , _listEvent{}
        , _listRemovedProperty{}
        , _listDevProperty{}
        , _listDevMethod{}
        , _ownInterfaces{}
        , _metadata{}
        , _derived{}
        , _typeID{ 0 }
        , _contentGeneration{ 0 }
        , _flags{ TypeDescFlag::None }
        , _alignment{ alignof( std::max_align_t ) }
        , _reservedPadding{ 0, 0, 0 }
    {
    }

    TypeInfo::~TypeInfo() = default;

    TypeInfo::TypeInfo( const TypeInfo& other )
        : TypeInfo()
    {
        *this = other;
    }

    TypeInfo::TypeInfo( TypeInfo&& other ) noexcept
        : TypeInfo()
    {
        *this = std::move( other );
    }

    void TypeInfo::clearInheritedProperties()
    {
        _derived._inheritedProperties.withdraw();
        _derived._derivedFlags.store( TypeDerivedFlag::None, std::memory_order_release );
    }

    void TypeInfo::rebuildDerivedCaches()
    {
        // 자기 이름 맵 — 자기 선언만 본다. 자기 내용이 바뀐 때(대입 · 첫 등록)만 짓는다: 자손을 다시 잇는 일은 자기 선언을 바꾸지 않으니
        // 잠금 없이 읽는 맵을 제자리에서 비우고 채우지 않는다.
        if ( _derived._bIsCacheBuilt == SW_FALSE )
        {
            _derived._mapNameToProperty.clear();
            _derived._mapNameToMethod.clear();
            _derived._mapNameToProperty.reserve( _listProperty.size() * 2 );
            _derived._mapNameToMethod.reserve( _listMethod.size() );
            for ( const PropertyInfo& propertyInfo : _listProperty )
            {
                TypeInfoInternal::addPropertyNames( _derived._mapNameToProperty, propertyInfo );
            }
            for ( const FunctionInfo& method : _listMethod )
            {
                _derived._mapNameToMethod[method._hashName] = &method;
            }
            _derived._bIsCacheBuilt = SW_TRUE;
        }

        // 부모가 없으면 `getProperties` 는 자기 목록을 본다 — 판을 짓지 않는다.
        if ( _parentFullyQualifiedName.empty() )
            return;

        // 새 판을 다 지은 뒤 한 번에 바꿔 끼운다(`InheritedPropertySlot`). 사슬을 모아 기반부터 단계마다 자기 선언 목록을 접는다.
        // 같은 타입이 사슬에 두 번 나오면 순환이다 — 자기 것만 둔다(로그는 잠금 밖 `TypeRegistry::rebuildAffected`).
        unique_ptr<InheritedPropertySlot::Snapshot> pSnapshot = make_unique<InheritedPropertySlot::Snapshot>();
        const Chain                                 chain     = getTypeChain();
        const uint32                                depth     = chain.isLoop() ? 1 : chain.size();

        vector<const PropertyInfo*>&         listProperty = pSnapshot->_listProperty;
        unordered_map<hashed_string, uint32> mapNameToIndex;
        for ( uint32 level = depth; level > 0; --level )
        {
            for ( const PropertyInfo& prop : chain[level - 1]->_listProperty )
            {
                const auto [iter, bInserted] = mapNameToIndex.emplace( prop._name, static_cast<uint32>( listProperty.size() ) );
                if ( bInserted )
                    listProperty.push_back( &prop );
                else
                    listProperty[iter->second] = &prop; // 파생이 같은 이름을 제자리에서 덮는다
            }
        }

        // 이름과 별칭에서 항목으로 가는 맵을 목록과 함께 만든다. 뒤의 항목(파생)이 앞(기반)을 덮는다.
        pSnapshot->_mapNameToProperty.reserve( listProperty.size() * 2 );
        for ( const PropertyInfo* pProp : listProperty )
        {
            TypeInfoInternal::addPropertyNames( pSnapshot->_mapNameToProperty, *pProp );
        }
        // 인터페이스 표도 기반부터 접는다. 같은 인터페이스가 두 번이면 앞(기반)의 것을 두고, 칸이 차면 멈춘다 — 둘 다 등록 검사가 오류로 알린다
        // (`TypeRegistry::reportInterfaceProblems` — 여기는 독점 잠금 안이라 로그를 남기지 않는다).
        for ( uint32 level = depth; level > 0; --level )
        {
            for ( const InterfaceTable::Entry& entry : chain[level - 1]->_ownInterfaces )
            {
                (void)pSnapshot->_interfaces.add( entry._interfaceName, entry._portOffset );
            }
            if ( chain[level - 1]->hasFlag( TypeDescFlag::RegisteredComponent ) )
                pSnapshot->_listRegisteredComponentType.push_back( chain[level - 1]->_fullyQualifiedName );
        }
        _derived._inheritedProperties.publish( std::move( pSnapshot ) );
    }

    void TypeInfo::invalidateDerivedCaches()
    {
        _derived = {};
        clearAncestorDisplay(); // 조상 테이블은 캐스트가 맨 앞 주소로 읽는 `_castHeader` 에 있어 묶음 밖이다
    }

    template <typename TSource>
    void TypeInfo::assignDeclared( TSource&& source )
    {
        // 목록 · 메타데이터만 값 범주를 따른다(이동 대입이면 옮긴다). 나머지는 복사해도 값이 같다.
        // NOLINTBEGIN(bugprone-use-after-move): `forward( source )._칸` 은 그 칸 하나만 옮긴다. 칸마다 한 번씩이라 옮긴 칸을 다시 읽지 않는다
        const TypeInfo& other     = source;
        _size                     = other._size;
        _alignment                = other._alignment;
        _destroyInstance          = other._destroyInstance;
        _addComponent             = other._addComponent;
        _pReadValidate            = other._pReadValidate;
        _pLayoutSchema            = other._pLayoutSchema;
        _pValueOps                = other._pValueOps;
        _name                     = other._name;
        _fullyQualifiedName       = other._fullyQualifiedName;
        _parentFullyQualifiedName = other._parentFullyQualifiedName;
        _moduleName               = other._moduleName;
        _listProperty             = std::forward<TSource>( source )._listProperty;
        _listMethod               = std::forward<TSource>( source )._listMethod;
        _listEvent                = std::forward<TSource>( source )._listEvent;
        _listRemovedProperty      = std::forward<TSource>( source )._listRemovedProperty;
        _listDevProperty          = std::forward<TSource>( source )._listDevProperty;
        _listDevMethod            = std::forward<TSource>( source )._listDevMethod;
        _ownInterfaces            = other._ownInterfaces;
        _metadata                 = std::forward<TSource>( source )._metadata;
        _typeID                   = other._typeID;
        _flags                    = other._flags;
        // NOLINTEND(bugprone-use-after-move)
        invalidateDerivedCaches();
    }

    TypeInfo& TypeInfo::operator=( const TypeInfo& other )
    {
        if ( this != &other )
            assignDeclared( other );
        return *this;
    }

    TypeInfo& TypeInfo::operator=( TypeInfo&& other ) noexcept
    {
        if ( this == &other )
            return *this;

        assignDeclared( std::move( other ) );

        // NOLINTNEXTLINE(bugprone-use-after-move): `assignDeclared` 는 목록 · 메타데이터만 옮긴다. 복사해 간 값 칸은 여기서 비운다
        other._typeID          = 0;
        other._size            = 0;
        other._destroyInstance = nullptr;
        other._addComponent    = nullptr;
        other.invalidateDerivedCaches(); // 옮겨 간 목록을 가리키던 맵을 남기지 않는다

        return *this;
    }

    TypeDerivedFlag TypeInfo::loadBuiltDerivedFlags() const
    {
        const TypeDerivedFlag flags = _derived._derivedFlags.load( std::memory_order_acquire );
        SW_ASSERT( EnumUtil::hasAnyFlag( flags, TypeDerivedFlag::Built ) && "판정을 구하지 않은 TypeInfo 다 — 레지스트리 밖 사본은 computeDerivedFlags 를 먼저 부른다" );
        return flags;
    }

    bool TypeInfo::hasSaveGameProperty() const
    {
        return EnumUtil::hasAnyFlag( loadBuiltDerivedFlags(), TypeDerivedFlag::HasSaveGameProperty );
    }

    uint32 TypeInfo::getSchemaLayoutHash() const
    {
        (void)loadBuiltDerivedFlags(); // 해시는 깃발의 acquire 뒤에 읽는다
        return _derived._schemaLayoutHash.load( std::memory_order_relaxed );
    }

    bool TypeInfo::hasValidator() const
    {
        return EnumUtil::hasAnyFlag( loadBuiltDerivedFlags(), TypeDerivedFlag::HasValidator );
    }

    bool TypeInfo::hasReadValidator() const
    {
        return EnumUtil::hasAnyFlag( loadBuiltDerivedFlags(), TypeDerivedFlag::HasReadValidator );
    }

    bool TypeInfo::hasRequiredProperty() const
    {
        return EnumUtil::hasAnyFlag( loadBuiltDerivedFlags(), TypeDerivedFlag::HasRequiredProperty );
    }

    void TypeInfo::computeDerivedFlags( const TypeResolver& resolver )
    {
        static const hashed_string kArrDynamicType[] = {
            hashed_string{ hashed_string::PredefinedNameType::NameType_string },
            hashed_string{ hashed_string::PredefinedNameType::NameType_hashed_string },
        };

        // 부모의 프로퍼티까지 본다. 자기 것만 보면 부모가 문자열이나 컨테이너를 가진 타입도 통째 복사로 간다.
        bool   bPOD       = true;
        bool   bSaveGame  = false;
        bool   bRequired  = false;
        uint64 layoutHash = 0;
        for ( const PropertyInfo& prop : getProperties() )
        {
            if ( prop._metadata->isAuthored() )
                layoutHash = Hasher{}.add( layoutHash ).add( TypeInfoInternal::computePropertyLayoutHash( prop ) ).finish();
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::SaveGame ) )
                bSaveGame = true;
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::Required ) )
                bRequired = true;
            if ( bPOD == false )
                continue;
            // 값이 객체 밖에 있는 프로퍼티는 객체를 통째로 복사해도 따라오지 않는다(그 위치를 찾는 슬롯 번호가 복사돼 두 객체가 한 위치를 나눠 쓴다).
            const bool bNotPODProperty = prop._bIsContainer == SW_TRUE || prop._container._category != ContainerCategory::None || prop.hasValueAccessor();
            if ( bNotPODProperty )
            {
                bPOD = false;
                continue;
            }
            for ( const hashed_string& dynamicType : kArrDynamicType )
            {
                if ( resolver.isSameType( prop._typeName, dynamicType ) ) // 잠금 안에서도 부르므로 찾기는 @p resolver 로 한다
                {
                    bPOD = false;
                    break;
                }
            }
        }
        _derived._schemaLayoutHash.store( static_cast<uint32>( layoutHash ^ ( layoutHash >> 32 ) ), std::memory_order_relaxed ); // 아래 판정 비트의 release 가 함께 발행한다
        const bool bValidator     = ReflectionValidation::computeHasValidator( *this, resolver );
        const bool bReadValidator = ReflectionValidation::computeHasReadValidator( *this, resolver );

        TypeDerivedFlag flags = TypeDerivedFlag::Built;
        if ( bPOD )
            flags = EnumUtil::setFlag( flags, TypeDerivedFlag::PODFastPath );
        if ( bSaveGame )
            flags = EnumUtil::setFlag( flags, TypeDerivedFlag::HasSaveGameProperty );
        if ( bValidator )
            flags = EnumUtil::setFlag( flags, TypeDerivedFlag::HasValidator );
        if ( bRequired )
            flags = EnumUtil::setFlag( flags, TypeDerivedFlag::HasRequiredProperty );
        if ( bReadValidator )
            flags = EnumUtil::setFlag( flags, TypeDerivedFlag::HasReadValidator );
        _derived._derivedFlags.store( flags, std::memory_order_release ); // 한 번에 바꾼다 — 읽기는 옛 판정이나 새 판정 하나를 본다
    }

    PropertyListView TypeInfo::getProperties( Scope scope ) const
    {
        if ( scope == Scope::Own || _parentFullyQualifiedName.empty() )
            return PropertyListView{ _listProperty.data(), _listProperty.size() };
        const InheritedPropertySlot::Snapshot& snapshot = loadInheritedProperties();
        return PropertyListView{ snapshot._listProperty.data(), snapshot._listProperty.size() };
    }

    const TypeInfo::InterfaceTable& TypeInfo::getInterfaces( Scope scope ) const
    {
        if ( scope == Scope::Own || _parentFullyQualifiedName.empty() )
            return _ownInterfaces;
        // 모든 컴포넌트 등록이 이 길을 지난다(`ComponentRegistry::addComponent`) — 레지스트리 밖 사본(테스트 목의 손 `TypeInfo`)은 판이 없고 상속한 표도 없으니 자기 표다.
        const InheritedPropertySlot::Snapshot* const pSnapshot = _derived._inheritedProperties.load();
        return pSnapshot != nullptr ? pSnapshot->_interfaces : _ownInterfaces;
    }

    const vector<hashed_string>& TypeInfo::getRegisteredComponentTypes() const
    {
        // 컴포넌트 형식은 모두 부모(`Component`)가 있다 — 판이 없는 것은 레지스트리 밖 사본(테스트 목의 손 `TypeInfo`)뿐이고, 올릴 목록이 없다.
        static const vector<hashed_string>           s_listEmpty;
        const InheritedPropertySlot::Snapshot* const pSnapshot = _derived._inheritedProperties.load();
        return pSnapshot != nullptr ? pSnapshot->_listRegisteredComponentType : s_listEmpty;
    }

    const PropertyInfo* TypeInfo::findPropertyByNameText( string_view nameText ) const
    {
        for ( const PropertyInfo& prop : getProperties() )
        {
            if ( prop.matchesNameText( nameText ) )
                return &prop;
        }
        return nullptr;
    }

    const TypeInfo::InheritedPropertySlot::Snapshot& TypeInfo::loadInheritedProperties() const
    {
        const InheritedPropertySlot::Snapshot* const pSnapshot = _derived._inheritedProperties.load();
        if ( pSnapshot == nullptr )
        {
            FatalFormat::reportFatalError( "TypeInfo %# has a parent but its inherited property list was not built - only TypeRegistry-owned types (rebuildDerivedCaches) can list inherited properties",
                                           _fullyQualifiedName.c_str() );
        }
        return *pSnapshot;
    }

    const TypeInfo* TypeInfo::getParentType() const
    {
        const TypeInfo* pParent = _derived._parentLink._pType.load( std::memory_order_acquire );
        // 레지스트리에 든 타입은 쓰기 쪽이 독점 잠금 안에서 링크를 바꿔 둔다(`TypeRegistry::relinkAffectedLocked`) — 비어 있으면 부모가 미등록이다.
        // 잠그지 않는다: 쓰기가 잠금을 쥔 채 사슬을 걷고(조상 표), 읽기가 세대마다 잠그면 별칭을 쉬지 않고 거는 쓰기와 잠금을 다툰다.
        if ( pParent != nullptr )
            return pParent;
        if ( _parentFullyQualifiedName.empty() || isRegistryOwned() )
            return nullptr;

        // 찾지 못한 이름은 세대가 같은 동안 다시 찾지 않는다. 등록되지 않는 기반(`Component`)을 부모로 둔 타입은 모두
        // 여기로 오므로 그때마다 레지스트리를 잠그고 찾지 않는다. 등록이나 해제가 세대를 올리면 한 번 더 찾는다.
        const uint32 generation = TypeRegistry::getGeneration();
        if ( _derived._parentMissGeneration.load( std::memory_order_acquire ) == generation )
            return nullptr;

        const TypeRegistry* const pRegistry = TypeRegistry::findBound();
        if ( pRegistry == nullptr )
            return nullptr; // 표가 묶이기 전이다. 못 찾음으로 적지 않아 묶인 뒤 다시 찾는다
        pParent = pRegistry->findType( _parentFullyQualifiedName );
        if ( pParent == this )
            pParent = nullptr;
        if ( pParent != nullptr )
            _derived._parentLink._pType.store( pParent, std::memory_order_relaxed );
        else
            _derived._parentMissGeneration.store( generation, std::memory_order_release );
        return pParent;
    }

    bool TypeInfo::isDerivedFrom( const hashed_string& targetFullyQualifiedName ) const
    {
        // 순환에서 멈춘다. 걸음 수를 세는 것이 방문 목록보다 싸고(할당 없음), 체인은 보통 다섯을
        // 넘지 않는다. 부모가 미등록이어도 `_parentFullyQualifiedName` 이 같으면 파생으로 본다. 모듈이 아직 로드되지
        // 않은 동안 이름으로 묻는 쪽(직렬화)이 그것에 기댄다.
        for ( const TypeInfo* pCurrent : getTypeChain() )
        {
            if ( pCurrent->_fullyQualifiedName == targetFullyQualifiedName || pCurrent->_name == targetFullyQualifiedName )
                return true;
            if ( pCurrent->_parentFullyQualifiedName.empty() )
                return false;
            if ( pCurrent->_parentFullyQualifiedName == targetFullyQualifiedName )
                return true;
        }
        return false;
    }

    // `TypeCastUtil::castTo` 는 `TypeInfo` 를 전방 선언만 보고 그 주소를 조상 표로 읽는다(`TypeCastHeader::of`) — 표가 맨 앞 멤버여야 한다.
    static_assert( offsetof( TypeInfo, _castHeader ) == 0, "TypeInfo::_castHeader must be the first member (castTo reads it through a forward-declared TypeInfo)" );
    // 부모 링크는 칸 접근이 아니라 형식 접근으로 막는다 — 칸 접근을 섞지 않아야 표준 배치가 남는다(위 offsetof).
    static_assert( std::is_standard_layout_v<TypeInfo::DerivedCache::ParentLink> && sizeof( TypeInfo::DerivedCache::ParentLink ) == sizeof( atomic<const TypeInfo*> ), "TypeParentLink must stay a bare atomic pointer" );

    bool TypeCastUtil::isTypeDerivedFromSlow( const TypeInfo* pType, const TypeInfo* pTarget )
    {
        return pType->isDerivedFromSlow( pTarget );
    }

    bool TypeInfo::isDerivedFromSlow( const TypeInfo* pTarget ) const
    {
        // 헤더의 인라인 버전이 nullptr, 자기 자신, 양쪽 모두 테이블이 있는 경우를 걸렀다. 레지스트리 밖 사본은 아직 만들지 않은 표를 여기서 만든다.
        // 레지스트리에 든 타입의 표는 쓰기 쪽만 짓는다 — 읽기가 함께 지으면 등록이 비운 표를 낡은 사슬로 다시 적을 수 있다. 표가 없으면 아래 순회가 답한다.
        uint8      selfDepth         = _castHeader._ancestorDepth.load( std::memory_order_acquire );
        const bool bSelfTableMissing = selfDepth == constant::reflection::kAncestorDepthUnknown && isRegistryOwned() == false;
        if ( bSelfTableMissing && computeAncestorDisplay() )
            selfDepth = _castHeader._ancestorDepth.load( std::memory_order_acquire );
        uint8      targetDepth         = pTarget->_castHeader._ancestorDepth.load( std::memory_order_acquire );
        const bool bTargetTableMissing = targetDepth == constant::reflection::kAncestorDepthUnknown && pTarget->isRegistryOwned() == false;
        if ( bTargetTableMissing && pTarget->computeAncestorDisplay() )
            targetDepth = pTarget->_castHeader._ancestorDepth.load( std::memory_order_acquire );
        if ( selfDepth < constant::reflection::kAncestorDisplayDepth && targetDepth < constant::reflection::kAncestorDisplayDepth )
        {
            // pTarget 의 자기 슬롯이 곧 pTarget 의 이름이다. 이름을 다시 계산하지 않는다.
            return targetDepth <= selfDepth && _castHeader._arrAncestorNameIndex[targetDepth].load( std::memory_order_relaxed ) ==
                                                   pTarget->_castHeader._arrAncestorNameIndex[targetDepth].load( std::memory_order_relaxed );
        }

        // 테이블이 없는 쪽(이름 없음, 순환, 테이블보다 깊은 체인)은 부모 포인터를 따라간다.
        for ( const TypeInfo* pCurrent : getTypeChain() )
        {
            if ( pCurrent == pTarget || TypeInfoInternal::isSameTypeName( *pCurrent, *pTarget ) )
                return true;
        }
        return false;
    }

    void TypeInfo::clearContent()
    {
        _listProperty.clear();
        _listDevProperty.clear(); // 비트 필드 · 컨테이너 함수가 내린 모듈 코드를 가리킨다
        _listDevMethod.clear();   // 호출 함수가 내린 모듈 코드를 가리킨다
        _listMethod.clear();
        _listEvent.clear();
        clearInheritedProperties();
        _derived._mapNameToProperty.clear();
        _derived._mapNameToMethod.clear();
        _metadata               = {};
        _destroyInstance        = nullptr;
        _addComponent           = nullptr;
        _derived._bIsCacheBuilt = SW_FALSE;
        _derived._inheritedProperties.publishEmpty(); // 묘비는 빈 목록이 답이다 — 든 포인터로 물어도 멈추지 않는다
        _pReadValidate = nullptr;
        _pLayoutSchema = nullptr;
        _pValueOps     = nullptr;
    }

    bool TypeInfo::computeAncestorDisplay() const
    {
        constexpr uint32 kNone = static_cast<uint32>( hashed_string::PredefinedNameType::NameType_None );

        // 자기부터 위로 이름을 모은다. 순환은 테이블 깊이에서 걸린다. 찾을 수 없는 부모는 체인의 끝이다. `Component`
        // 처럼 등록되지 않은 기반은 이름만 적혀 있으므로, 그 이름을 실패한 캐스트마다 잠그고 레지스트리에서 찾지 않는다.
        // 부모가 나중에 등록되면 registerClass 가 테이블을 모두 비우므로 그때 다시 이어진다.
        uint32      arrChain[constant::reflection::kAncestorDisplayDepth];
        uint32      chainCount = 0;
        const Chain chain      = getTypeChain();
        // 고리 · 상한에서 끝난 사슬은 표를 만들지 않는다.
        bool bTableable = chain.isLoop() == false && chain._bCapped == SW_FALSE;
        for ( uint32 level = 0; level < chain.size() && bTableable; ++level )
        {
            const uint32 nameIndex = TypeInfoInternal::getCanonicalNameIndex( *chain[level] );
            bTableable             = chainCount < constant::reflection::kAncestorDisplayDepth && nameIndex != kNone;
            if ( bTableable )
                arrChain[chainCount++] = nameIndex;
        }
        if ( bTableable == false )
        {
            _castHeader._ancestorDepth.store( constant::reflection::kAncestorDepthNone, std::memory_order_release );
            return false;
        }

        // 루트가 0 번 슬롯이 되도록 뒤집어 적고, 깊이는 마지막에 publish 한다. 깊이를 본 쪽은 슬롯이 다 채워진 뒤에 보게 된다.
        for ( uint32 index = 0; index < chainCount; ++index )
        {
            _castHeader._arrAncestorNameIndex[index].store( arrChain[chainCount - 1 - index], std::memory_order_relaxed );
        }
        _castHeader._ancestorDepth.store( static_cast<uint8>( chainCount - 1 ), std::memory_order_release );
        return true;
    }

    TypeInfo::Chain TypeInfo::getTypeChain() const
    {
        // 부모 사슬을 손으로 따라가는 유일한 자리다. 고리 · 상한을 여기서만 막는다.
        Chain           chain;
        const TypeInfo* pCurrent = this;
        while ( pCurrent != nullptr )
        {
            for ( uint32 seen = 0; seen < chain._count && chain._bLoop == SW_FALSE; ++seen )
            {
                chain._bLoop = chain._arrType[seen] == pCurrent ? SW_TRUE : SW_FALSE;
            }
            if ( chain._bLoop != SW_FALSE )
                break;
            if ( chain._count == constant::reflection::kParentChainLimits._maxDepth )
            {
                chain._bCapped = SW_TRUE;
                break;
            }
            chain._arrType[chain._count++] = pCurrent;
            if ( pCurrent->_parentFullyQualifiedName.empty() )
                break;
            pCurrent = pCurrent->getParentType();
        }
        return chain;
    }

    const EventInfo* TypeInfo::findEvent( const hashed_string& eventName, Scope scope ) const
    {
        if ( scope == Scope::Own )
            return VectorUtil::findBy<&EventInfo::_name>( _listEvent, eventName );
        for ( const TypeInfo* pLevel : getTypeChain() )
        {
            const EventInfo* pEvent = pLevel->findEvent( eventName, Scope::Own );
            if ( pEvent != nullptr )
                return pEvent;
        }
        return nullptr;
    }

    const FunctionInfo* TypeInfo::findMethod( const hashed_string& methodName, Scope scope ) const
    {
        if ( scope == Scope::Own )
        {
            if ( _derived._bIsCacheBuilt == SW_FALSE || _listMethod.size() <= constant::reflection::kLinearSearchThreshold )
                return VectorUtil::findBy<&FunctionInfo::_hashName>( _listMethod, methodName );

            const auto it = _derived._mapNameToMethod.find( methodName );
            return it != _derived._mapNameToMethod.end() ? it->second : nullptr;
        }
        for ( const TypeInfo* pLevel : getTypeChain() )
        {
            const FunctionInfo* pMethod = pLevel->findMethod( methodName, Scope::Own );
            if ( pMethod != nullptr )
                return pMethod;
        }
        return nullptr;
    }

    const PropertyInfo* TypeInfo::findProperty( const hashed_string& propertyNameOrAlias, Scope scope ) const
    {
        // 부모가 없으면 기반까지 보는 조회도 자기 목록만 본다.
        if ( scope == Scope::Own || _parentFullyQualifiedName.empty() )
        {
            if ( _derived._bIsCacheBuilt == SW_FALSE || _listProperty.size() <= constant::reflection::kLinearSearchThreshold )
            {
                return VectorUtil::findIf( _listProperty, [&]( const PropertyInfo& propertyInfo )
                { return propertyInfo.matchesName( propertyNameOrAlias ); } );
            }

            const auto it = _derived._mapNameToProperty.find( propertyNameOrAlias );
            return it != _derived._mapNameToProperty.end() ? it->second : nullptr;
        }
        // 목록과 맵을 같은 판에서 읽는다 — 그 사이 다른 판이 발행돼도 섞이지 않는다.
        const InheritedPropertySlot::Snapshot& snapshot = loadInheritedProperties();
        const PropertyListView                 listWithBase{ snapshot._listProperty.data(), snapshot._listProperty.size() };

        // 작으면 선형으로 찾는다. 뒤(파생)부터 보아 병합 규칙(파생이 이긴다)과 같은 결과를 낸다.
        if ( listWithBase.size() <= constant::reflection::kLinearSearchThreshold )
        {
            for ( size_t index = listWithBase.size(); index > 0; --index )
            {
                const PropertyInfo& prop = listWithBase[index - 1];
                if ( prop.matchesName( propertyNameOrAlias ) )
                    return &prop;
            }
            return nullptr;
        }

        const auto it = snapshot._mapNameToProperty.find( propertyNameOrAlias );
        return it != snapshot._mapNameToProperty.end() ? it->second : nullptr;
    }

    const PropertyInfo& TypeInfo::requireCodeProperty( const hashed_string& propertyNameOrAlias ) const
    {
        const PropertyInfo* pProperty = findProperty( propertyNameOrAlias );
        // 개발 구성 칸은 병합 목록 밖이다 — 자기부터 기반으로 올라가며 찾는다(파생이 이긴다). 배포 구성은 목록이 늘 비어 있다.
        for ( const TypeInfo* pLevel : getTypeChain() )
        {
            if ( pProperty != nullptr )
                break;
            pProperty = VectorUtil::findIf( pLevel->_listDevProperty, [&propertyNameOrAlias]( const PropertyInfo& prop )
            { return prop.matchesName( propertyNameOrAlias ); } );
        }
        if ( pProperty == nullptr )
            FatalFormat::reportFatalError( "TypeInfo %# has no property %# - code names it, so the name or the PROPERTY() is wrong", _name.c_str(), propertyNameOrAlias.c_str() );
        return *pProperty;
    }

    const DevMethodInfo& TypeInfo::requireDevMethod( const hashed_string& methodName, uint64 signatureKey ) const
    {
        const DevMethodInfo* pMethod = nullptr;
        for ( const TypeInfo* pLevel : getTypeChain() )
        {
            pMethod = VectorUtil::findIf( pLevel->_listDevMethod, [&methodName]( const DevMethodInfo& method )
            { return method._name == methodName; } );
            if ( pMethod != nullptr )
                break;
        }
        if ( pMethod == nullptr )
            FatalFormat::reportFatalError( "TypeInfo %# has no dev method %# - code names it, so the name or the FUNCTION( TestCallable ) is wrong", _name.c_str(), methodName.c_str() );
        if ( pMethod->_signatureKey != signatureKey )
            FatalFormat::reportFatalError( "TypeInfo %# dev method %# is called with another signature than its declaration - the arguments would be read as the wrong types", _name.c_str(), methodName.c_str() );
        return *pMethod;
    }
} // namespace sw
