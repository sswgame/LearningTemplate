#include "pch.h"

#include "Foundation/Reflection/TypeRegistry.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/pair.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionConstants.h"
#include "Foundation/Reflection/ReflectionEnumNames.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"
#include "Foundation/Reflection/TypeRegistrar.h"

/**
 * @file TypeRegistry.cpp
 * @brief 형식 · 열거형 표 — 등록 · 조회 · 모듈 내림 · 별칭입니다.
 */
namespace sw
{
    namespace
    {
        /** @brief 타입 테이블의 세대입니다(`TypeRegistry::getGeneration`). 타입 · 열거형의 등록, 별칭, 모듈 해제, 레지스트리 파괴마다 오릅니다. */
        atomic<uint32> s_typeTableGeneration{ 0 };

        struct ReflectionInternal
        {
            /** @brief `describeType` 의 인자 목록입니다. `타입 이름 = 기본값` 형태입니다. */
            template <typename TBuilder>
            static void appendParameterList( TBuilder& out, const vector<FunctionParameterInfo>& listParameter )
            {
                for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
                {
                    const FunctionParameterInfo& parameter = listParameter[paramIndex];
                    out.appendFormat( "%#%#", paramIndex == 0 ? "" : ", ", parameter._typeName.c_str() );
                    if ( parameter._name.empty() == false )
                        out.appendFormat( " %#", parameter._name.c_str() );
                    if ( parameter.hasDefaultValue() )
                        out.appendFormat( " = %#", parameter._defaultValue.c_str() );
                }
            }

            /**
             * @brief 이름 해시가 같은데 값이 다른 열거자 둘을 찾습니다. 없으면 false 입니다.
             * @details 바이너리는 enum 을 열거자 이름 해시로 싣는다(대소문자 무시). 같은 해시의 두 이름(`Red` 와 `RED`, 드물게 FNV 충돌)이 다른 값을
             *          가리키면 저장된 데이터가 어느 쪽으로 읽힐지 정해지지 않는다. 텍스트 읽기도 대소문자를 무시하므로 같은 모호함이다.
             *          같은 값을 가리키는 별칭은 괜찮다. 세 테이블(값 → 이름, 이름 → 값, 옛 이름 리다이렉트)을 모두 본다. 대소문자만 다른 두 이름은 intern 에서 한 이름이 되어 이름 → 값 테이블에는
             *          하나만 남고(뒤의 값이 이긴다), 값 → 이름 테이블에서만 두 값이 같은 이름을 가리킨다.
             */
            [[nodiscard]] static bool tryFindNameHashClash( const EnumInfo& info, hashed_string& outFirstName, int64& outFirstValue, hashed_string& outSecondName,
                                                            int64& outSecondValue )
            {
                unordered_map<uint32, pair<hashed_string, int64>> mapHashToName;
                const auto                                        isClash = [&]( const hashed_string& name, int64 value ) -> bool
                {
                    const auto [iter, bInserted] = mapHashToName.emplace( static_cast<uint32>( name.getHash() ), make_pair( name, value ) );
                    if ( bInserted || iter->second.second == value )
                        return false;
                    outFirstName   = iter->second.first;
                    outFirstValue  = iter->second.second;
                    outSecondName  = name;
                    outSecondValue = value;
                    return true;
                };
                for ( const auto& [value, name] : info._mapValueToName )
                {
                    if ( isClash( name, value ) )
                        return true;
                }
                for ( const auto& [name, value] : info._mapNameToValue )
                {
                    if ( isClash( name, value ) )
                        return true;
                }
                // 옛 이름도 같은 해시 공간이다. 옛 이름이 지금 이름과 해시가 같은데 다른 값이면 저장된 바이트가 어느 쪽으로 읽힐지 정해지지 않는다.
                for ( const auto& [name, value] : info._mapRedirectNameToValue )
                {
                    if ( isClash( name, value ) )
                        return true;
                }
                return false;
            }
            /**
             * @brief canonical FQN 의 네임스페이스를 alias 앞에 붙입니다.
             * @details REFLECT(Alias=Foo) 는 리프 이름만 적으므로, registerClass 가 FQN 과 리프를
             *          모두 등록하는 것과 맞추려면 별칭도 FQN 형태를 함께 등록해야 합니다.
             * @return 네임스페이스가 없거나 alias 가 이미 한정되어 있으면 빈 문자열입니다.
             */
            static string qualifyAliasWithNamespace( const utf8* pAliasName, const utf8* pCanonicalName )
            {
                const string_view alias{ pAliasName };
                const string_view canonical{ pCanonicalName };
                if ( alias.find( constant::reflection::kScopeDelimiter ) != string_view::npos )
                    return {};

                const size_t lastScope = canonical.rfind( constant::reflection::kScopeDelimiter );
                if ( lastScope == string_view::npos )
                    return {};

                string qualified{ canonical.substr( 0, lastScope + 2 ) };
                qualified.append( alias.data(), alias.size() );
                return qualified;
            }
        };

        struct TypeRegistryInternal
        {
            /** @brief 해시 표 충돌을 오류로 남깁니다(잠금 밖). 비어 있으면 아무것도 하지 않습니다. */
            static void reportWireTypeNameClash( string_view clash )
            {
                if ( clash.empty() )
                    return;
                SW_LOG_ERROR_ID( "Reflection.TypeNameHashClash", "Reflected type or enum names '%#' share a 32-bit name hash - binary tags record that hash, so the later name is not registered "
                                                                 "for it and its saved fields cannot be converted; rename one",
                                 clash );
            }

            /**
             * @brief 사슬(조상 포함)에서 같은 인터페이스를 두 번 내보내거나 인터페이스가 상한(`kMaxInterfaceCount`)을 넘는 형식을 오류로 알립니다(`Reflection.InterfaceExportedTwice` · `Reflection.InterfaceTableFull`).
             * @details 상속 병합(`TypeInfo::rebuildDerivedCaches`)은 독점 잠금 안이라 앞의 것을 두고 조용히 넘는다 — 찾기가 어느 포트를 고를지 정하지 못하는 모양을 여기서 멈춘다.
             */
            static void reportInterfaceProblems( const vector<TypeInfo*>& listType )
            {
                for ( const TypeInfo* pType : listType )
                {
                    TypeInterfaceTable merged;
                    for ( const TypeInfo* pDeclaring : pType->getTypeChain() )
                    {
                        for ( const TypeInterfaceEntry& entry : pDeclaring->_ownInterfaces )
                        {
                            if ( merged.find( entry._interfaceName ) != nullptr )
                            {
                                SW_LOG_ERROR_ID( "Reflection.InterfaceExportedTwice", "'%#' exports interface '%#' twice (through '%#') - findInterface cannot choose a port; keep one REFLECT_INTERFACE line in the chain",
                                                 pType->_fullyQualifiedName.c_str(), entry._interfaceName.c_str(), pDeclaring->_fullyQualifiedName.c_str() );
                                continue;
                            }
                            if ( merged.add( entry._interfaceName, entry._portOffset ) == false )
                            {
                                SW_LOG_ERROR_ID( "Reflection.InterfaceTableFull", "'%#' exports more than %# interfaces - '%#' is not found by findInterface; raise constant::reflection::kMaxInterfaceCount",
                                                 pType->_fullyQualifiedName.c_str(), constant::reflection::kMaxInterfaceCount, entry._interfaceName.c_str() );
                            }
                        }
                    }
                }
            }
        };
    } // namespace

    namespace generated
    {
        void forceLinkBuiltinTypes();
    } // namespace generated

    TypeRegistry::TypeRegistry()
        : _bAllModuleTypesRegistered{ false }
    {
        generated::forceLinkBuiltinTypes();
    }

    uint32 TypeRegistry::getGeneration()
    {
        return s_typeTableGeneration.load( std::memory_order_acquire );
    }

    TypeRegistry* TypeRegistry::findBound()
    {
        const SubsystemSlot& slot = s_subsystemSlot;
#if defined( SW_DO_CHECKS )
        // 엔진 창구(`engine::recordSubsystemSlotLookup`)와 같은 초기화 중 의존 검사다. 리플렉션을 의존으로 적지 않은 서브시스템의 초기화가 여기서 잡힌다.
        if ( slot._pOwner != nullptr )
            SubsystemCollection::recordInitializeLookup( *slot._pOwner );
#endif
        return static_cast<TypeRegistry*>( slot._pBound );
    }

    TypeRegistry& TypeRegistry::getBound()
    {
        TypeRegistry* const pRegistry = findBound();
        if ( pRegistry == nullptr )
            ::sw::internal::reportContractViolation( kSubsystemSlotTypeName ); // 모든 구성에서 멈춘다(엔진 창구와 같다)
        return *pRegistry;
    }

    void TypeRegistry::markAllModuleTypesRegistered()
    {
        _bAllModuleTypesRegistered.store( true, std::memory_order_release );
    }

    bool TypeRegistry::isEveryModuleTypeRegistered() const
    {
        return _bAllModuleTypesRegistered.load( std::memory_order_acquire );
    }
    TypeRegistry::~TypeRegistry()
    {
        // 이 레지스트리가 가진 TypeInfo · EnumInfo 가 사라진다. 세대를 담은 타입 캐시(`TypeCacheSlot`)가 다음 호출에 다시 찾게 한다.
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
    }

    static atomic<uint32> _s_typeIDCounter{ 0 }; // 실행 중에만 쓰는 로컬 인덱스(직렬화하지 않으므로 플랫폼과 무관하다)

    void TypeRegistry::registerType( const TypeDesc& desc )
    {
        registerClass( TypeInfo{ desc } );
        for ( uint32 index = 0; index < desc._aliasCount; ++index )
        {
            registerTypeAlias( desc._ppAlias[index], desc._pFullyQualifiedName );
        }
        for ( uint32 index = 0; index < desc._retiredTypeNameCount; ++index )
        {
            registerRetiredTypeName( desc._ppRetiredTypeName[index] );
        }
    }

    void TypeRegistry::registerEnum( const EnumInfoDesc& desc )
    {
        registerEnum( EnumInfo::createFromDesc( desc ) );
        for ( uint32 index = 0; index < desc._aliasCount; ++index )
        {
            registerEnumAlias( desc._ppAlias[index], desc._pFullyQualifiedName );
        }
    }

    void TypeRegistry::registerClass( TypeInfo info )
    {
        // 모듈 이름은 생성 코드가 찍은 것(CMake 가 대상마다 `--module` 로 정한다)이 답이다 - 올리는 쪽 이름으로 덮어쓰지 않는다.
        // 예전에는 올리는 쪽 이름이 이겨, 늦게 올라온 공용 모듈의 타입이 남의 모듈로 등록돼 그 모듈을 내릴 때 함께 사라졌다.
        if ( info._moduleName.empty() )
            reportFatalError( "Reflected type %# has no module name - its registrar was not generated by ReflectionParser --module", info._fullyQualifiedName.c_str() );
        // 범위 검사가 읽지 못하는 칸의 Min · Max · MaxCount 는 아무것도 막지 않는다. 적힌 경계가 지켜지는 것처럼 보이지 않게 등록에서 멈춘다.
        // 잠금 앞에서 본다. 별칭 형식 이름(`int` 등)은 `findBuiltinIndex` 가 이 레지스트리의 `findType` 으로 푸는데, 쓰기 잠금 안이면 같은 `shared_mutex` 를 다시 잡아 멈춘다.
        // 에디터 메타데이터(`attachEditorMetadata`)는 범위 칸을 바꾸지 않는다.
        for ( const PropertyInfo& prop : info._listProperty )
        {
            if ( prop.isDeclaredRangeReadable() == false )
            {
                reportFatalError( "%#::%# declares Min/Max but the range check cannot read a %# value - drop the range or use a number, time point or vector field",
                                  info._fullyQualifiedName.c_str(), prop._name.c_str(), prop._bIsContainer == SW_TRUE ? prop._elementTypeName.c_str() : prop._typeName.c_str() );
            }
            if ( prop.isDeclaredMaxCountReadable() == false )
            {
                reportFatalError( "%#::%# declares MaxCount but a %# value has no length to count - MaxCount applies to string, DynamicBitset and container fields only",
                                  info._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }
        }

        UniqueLock<shared_mutex> lock{ _mutex };
        TypeInfo                 stored = std::move( info ); // 생성 코드는 옮겨 넘긴다. 프로퍼티 목록을 다시 복사하지 않는다
        attachEditorMetadata( stored );

        // 타입 하나가 곧 TypeInfo 하나다. 짧은 이름 키는 복사본이 아니라 FQN 을 가리킨다. 복사본을 두면
        // `findType("sw::Foo")` 와 `findType("Foo")` 가 서로 다른 포인터를 반환하고, `const TypeInfo*` 를 키로 쓰는 쪽이
        // 그 둘을 다른 타입으로 본다.
        const hashed_string canonicalKey =
            stored._fullyQualifiedName.empty() == false ? stored._fullyQualifiedName : stored._name;

        auto existingIt = _mapFqnToClassType.find( canonicalKey );
        if ( existingIt != _mapFqnToClassType.end() )
            stored._typeID = existingIt->second->_typeID;
        else
            stored._typeID = _s_typeIDCounter.fetch_add( 1, std::memory_order_relaxed ) + 1;

        const hashed_string canonicalName = stored._name.empty() == false ? stored._name : stored._fullyQualifiedName;
        const hashed_string shortName     = stored._name; // 아래에서 `stored` 를 옮긴다

        // 같은 FQN 이 있으면(핫 리로드 · 묘비) 새 객체로 판을 바꾼다. 옛 객체를 제자리에서 덮으면(`operator=`) 잠금 없이 든 포인터로 목록을 읽던
        // 스레드가 반쯤 옮겨진 벡터를 본다. 옛 객체는 죽은 채(`isAlive` false) 내용 그대로 레지스트리가 사는 동안 남는다 — 든 포인터의 읽기는 온전한
        // 옛 내용을 끝까지 보고, 낡음은 살아 있음 · 내용 세대(`PropertyHandle`)로 안다. 이름 조회 · 세대를 담은 캐시(`TypeLookupCache`)는 세대가 올라
        // 새 객체를 찾고, 자손의 부모 링크는 아래에서 이 타입과 자손을 다시 이을 때 새 객체로 바뀐다(배치 안이면 배치 끝이).
        // 언리얼 핫 리로드도 새 `UClass` 를 만들고 옛 것(REINST_)을 남겨 둔다.
        if ( existingIt != _mapFqnToClassType.end() )
        {
            unique_ptr<TypeInfo>& pSlot = existingIt->second;
            pSlot->_castHeader._bAlive.store( SW_FALSE, std::memory_order_release );
            _uniqueBatchRoot.erase( pSlot.get() ); // 배치 안 재등록 — 물러난 판은 자손 찾기의 뿌리가 아니다(새 판을 아래에서 넣는다)
            _listRetiredClassType.push_back( std::move( pSlot ) );
            pSlot = make_unique<TypeInfo>( std::move( stored ) );
        }
        else
        {
            _mapFqnToClassType.emplace( canonicalKey, make_unique<TypeInfo>( std::move( stored ) ) );
        }
        string wireNameClash;
        assignWireTypeNameLocked( canonicalKey, canonicalName, WireTypeKind::Class, wireNameClash );
        const TypeInfo* const pRegistered = _mapFqnToClassType.find( canonicalKey )->second.get();
        hashed_string         shadowedFqn;
        const bool            bReloading = RegistrationReloadScope::isActive();
        if ( shortName.empty() == false && shortName != canonicalKey )
        {
            // 짧은 이름이 이미 다른 살아 있는 타입을 가리키면 겹침이다. 씬, 프리팹, `addComponentByName` 은 짧은 이름으로 찾는다.
            // 리로드 밖에서는 나중 것을 거절하고 먼저 것을 둔다(`RegistrationList::add` 와 같은 규칙). 교체 이미지를 올리는 동안(`RegistrationReloadScope`)은
            // 나중 것이 이긴다. 네임스페이스를 옮긴 새 판이 옛 FQN 타입이 아직 살아 있을 때 오르므로, 먼저 것을 두면 열린 씬 · 프리팹이 새 타입을 찾지 못한다.
            // 언리얼 핫 리로드도 새 `UClass` 가 이름을 이어받는다.
            const auto previousIt = _mapAliasToFqn.find( shortName );
            if ( previousIt != _mapAliasToFqn.end() && previousIt->second != canonicalKey )
            {
                const auto previousTypeIt = _mapFqnToClassType.find( previousIt->second );
                if ( previousTypeIt != _mapFqnToClassType.end() && previousTypeIt->second->isAlive() )
                    shadowedFqn = previousIt->second;
            }
            if ( shadowedFqn.empty() || bReloading )
            {
                _mapAliasToFqn.insert_or_assign( shortName, canonicalKey );
                assignWireTypeNameLocked( shortName, canonicalName, WireTypeKind::Class, wireNameClash );
            }
        }
        // 테이블이 바뀌었으니 세대를 올린다. 기록해 둔 빈 결과(`TypeLookupCache` 의 미등록, 찾지 못한 부모)를 다음 조회가 다시 찾는다.
        // 그 세대가 이 내용의 세대다 — 다시 등록하면 오래 든 프로퍼티 참조(`PropertyHandle`)가 낡는다.
        const uint32 contentGeneration                                      = s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel ) + 1;
        _mapFqnToClassType.find( canonicalKey )->second->_contentGeneration = contentGeneration;

        // 사슬이 바뀌었을 수 있다 — 재등록은 부모를 바꿀 수 있고, 새 타입은 누군가의 비어 있던 부모일 수 있다. 그 타입과 자손만 비우고 다시 짓는다.
        // 배치 안이면 모아 두고 배치 끝이 한 번에 찾는다(등록마다 찾으면 배치가 O(타입²) 이다).
        vector<TypeInfo*> listAffected;
        if ( _batchDepth != 0 )
        {
            _uniqueBatchRoot.insert( pRegistered );
        }
        else
        {
            collectAffectedLocked( unordered_set<const TypeInfo*>{ pRegistered }, listAffected );
            relinkAffectedLocked( listAffected );
        }

        // 로그는 잠금 밖에서 남긴다. 리스너가 레지스트리를 다시 물어도 멈추지 않게 하려는 것이다.
        lock.unlock();
        rebuildAffected( listAffected );
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
        if ( shadowedFqn.empty() == false && bReloading )
        {
            SW_LOG_WARNING_ID( "Reflection.TypeShortNameCollision", "Reflected type name '%#' now means %# and no longer %# - short names must be unique (scenes, prefabs and "
                                                                    "addComponentByName look types up by them)",
                               shortName.c_str(), canonicalKey.c_str(), shadowedFqn.c_str() );
        }
        else if ( shadowedFqn.empty() == false )
        {
            SW_LOG_ERROR_ID( "Reflection.TypeShortNameCollision", "Reflected type name '%#' already means %# - %# is reachable only by its full name; short names must be unique "
                                                                  "(scenes, prefabs and addComponentByName look types up by them)",
                             shortName.c_str(), shadowedFqn.c_str(), canonicalKey.c_str() );
        }
    }

    void TypeRegistry::assignWireTypeNameLocked( const hashed_string& name, const hashed_string& wireName, const WireTypeKind kind, string& inoutClash )
    {
        if ( name.empty() )
            return;
        // 같은 해시의 항목이 종류가 다르면(클래스 ↔ enum, 지운 이름) 이름이 같아도 충돌이다 — 예전에는 나중 등록이 조용히 이겼다.
        const WireTypeEntry* const pExisting = _wireTypeNameIndex.find( name.getHash() );
        if ( pExisting != nullptr && pExisting->_kind != kind )
        {
            if ( inoutClash.empty() )
            {
                StringBuilder<constant::buffer::kMax256> clash;
                clash.appendFormat( "%# (already names %#)", name.c_str(), pExisting->_kind == WireTypeKind::Retired ? "a removed type" : pExisting->_name.c_str() );
                inoutClash = string( clash.view() );
            }
            return;
        }
        const expected<void> assigned = _wireTypeNameIndex.assign( name.view(), name.getHash(), WireTypeEntry{ wireName, kind } );
        if ( assigned.has_value() == false && inoutClash.empty() )
            inoutClash = string( assigned.error().detail() );
    }

    void TypeRegistry::registerRetiredTypeName( const utf8* pRetiredName )
    {
        if ( StringUtil::isNullOrEmpty( pRetiredName ) )
            return;
        const hashed_string      retiredName{ pRetiredName };
        string                   wireNameClash;
        UniqueLock<shared_mutex> lock{ _mutex };
        VectorUtil::addUnique( _listRetiredTypeName, retiredName );
        assignWireTypeNameLocked( retiredName, hashed_string{}, WireTypeKind::Retired, wireNameClash );
        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
    }

    void TypeRegistry::registerEnum( const EnumInfo& info )
    {
        UniqueLock<shared_mutex> lock{ _mutex };
        if ( info._moduleName.empty() )
            reportFatalError( "Reflected enum %# has no module name - its registrar was not generated by ReflectionParser --module", info._fullyQualifiedName.c_str() );
        EnumInfo stored = info;
        attachEditorMetadata( stored );

        // 같은 FQN 이면 새 객체로 판을 바꾼다(`registerClass` 와 같은 규칙) — 옛 객체에 덮어쓰면 잠금 없이 든 포인터로 이름 표를 읽던 스레드가 옮겨지는 맵을 본다.
        // 옛 판은 내용 그대로 레지스트리가 사는 동안 남고, 그 판을 가리키던 이름 · 별칭은 새 판으로 옮긴다(세대를 담은 캐시 `EnumNameCache` 는 세대가 올라 다시 찾는다).
        unique_ptr<EnumInfo>& pOwned   = _mapFqnToEnum[stored._fullyQualifiedName];
        EnumInfo* const       pRetired = pOwned.get();
        if ( pRetired != nullptr )
            _listRetiredEnum.push_back( std::move( pOwned ) );
        pOwned              = make_unique<EnumInfo>( std::move( stored ) );
        EnumInfo* pEnumInfo = pOwned.get();
        if ( pRetired != nullptr )
        {
            for ( auto& [name, pNamed] : _mapNameToEnum )
            {
                (void)name;
                if ( pNamed == pRetired )
                    pNamed = pEnumInfo;
            }
        }
        _mapNameToEnum.insert_or_assign( pEnumInfo->_fullyQualifiedName, pEnumInfo );
        string wireNameClash;
        assignWireTypeNameLocked( pEnumInfo->_fullyQualifiedName, pEnumInfo->_fullyQualifiedName, WireTypeKind::Enum, wireNameClash );
        hashed_string shadowedFqn;
        const bool    bReloading = RegistrationReloadScope::isActive();
        if ( pEnumInfo->_name.empty() == false && pEnumInfo->_name != pEnumInfo->_fullyQualifiedName )
        {
            // 타입과 같은 규칙이다. 짧은 이름이 다른 enum 을 가리키고 있으면 리로드 밖에서는 먼저 것을 둔다(에셋의 enum 필드는 짧은 이름으로 찾기도 한다).
            const auto previousIt = _mapNameToEnum.find( pEnumInfo->_name );
            if ( previousIt != _mapNameToEnum.end() && previousIt->second != pEnumInfo )
                shadowedFqn = previousIt->second->_fullyQualifiedName;
            if ( shadowedFqn.empty() || bReloading )
            {
                _mapNameToEnum.insert_or_assign( pEnumInfo->_name, pEnumInfo );
                assignWireTypeNameLocked( pEnumInfo->_name, pEnumInfo->_fullyQualifiedName, WireTypeKind::Enum, wireNameClash );
            }
        }
        // 이름의 답이 없음에서 이 열거형으로 바뀔 수 있다. 미등록을 기록해 둔 열거형 캐시(`EnumNameCache`)가 다시 찾게 한다.
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );

        hashed_string clashFirst;
        hashed_string clashSecond;
        int64         clashFirstValue{ 0 };
        int64         clashSecondValue{ 0 };
        const bool    bNameClash = ReflectionInternal::tryFindNameHashClash( *pEnumInfo, clashFirst, clashFirstValue, clashSecond, clashSecondValue );
        const string  enumName( pEnumInfo->_fullyQualifiedName.c_str() );

        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
        if ( shadowedFqn.empty() == false && bReloading )
        {
            SW_LOG_WARNING_ID( "Reflection.EnumShortNameCollision", "Reflected enum name '%#' now means %# and no longer %# - short names must be unique",
                               pEnumInfo->_name.c_str(), pEnumInfo->_fullyQualifiedName.c_str(), shadowedFqn.c_str() );
        }
        else if ( shadowedFqn.empty() == false )
        {
            SW_LOG_ERROR_ID( "Reflection.EnumShortNameCollision", "Reflected enum name '%#' already means %# - %# is reachable only by its full name; short names must be unique",
                             pEnumInfo->_name.c_str(), shadowedFqn.c_str(), pEnumInfo->_fullyQualifiedName.c_str() );
        }
        if ( bNameClash )
        {
            SW_LOG_ERROR_ID( "Reflection.EnumeratorHashClash", "Enum %# has enumerators '%#' (%#) and '%#' (%#) with the same name hash but different values - binary saves and "
                                                               "case-insensitive text cannot tell them apart; rename one",
                             enumName.c_str(), clashFirst.c_str(), clashFirstValue, clashSecond.c_str(), clashSecondValue );
        }
    }

    void TypeRegistry::attachEditorMetadata( TypeInfo& info )
    {
        const TypeEditorMetadataSource* pSource = TypeEditorMetadataRegistry::find( info._fullyQualifiedName.view() );
        if ( pSource == nullptr )
            return;
        unique_ptr<TypeEditorMetadataSet> pSet = make_unique<TypeEditorMetadataSet>();
        pSource->fill( *pSet );
        info._metadata.edit()._pEditor = &pSet->_type;
        for ( PropertyInfo& prop : info._listProperty )
        {
            const auto iter = pSet->_mapProperty.find( prop._name );
            if ( iter != pSet->_mapProperty.end() )
                prop._metadata.edit()._pEditor = &iter->second;
        }
        for ( EventInfo& event : info._listEvent )
        {
            const auto iter = pSet->_mapEvent.find( event._name );
            if ( iter != pSet->_mapEvent.end() )
                event._metadata.edit()._pEditor = &iter->second;
        }
        for ( FunctionInfo& method : info._listMethod )
        {
            const auto iter = pSet->_mapFunction.find( method._hashName );
            if ( iter != pSet->_mapFunction.end() )
                method._metadata.edit()._pEditor = &iter->second;
        }
        unique_ptr<TypeEditorMetadataSet>& pSlot = _mapTypeEditorMetadata[info._fullyQualifiedName];
        if ( pSlot != nullptr )
            _listRetiredTypeEditorMetadata.push_back( std::move( pSlot ) );
        pSlot = std::move( pSet );
    }

    void TypeRegistry::attachEditorMetadata( EnumInfo& info )
    {
        const EnumEditorMetadataSource* pSource = EnumEditorMetadataRegistry::find( info._fullyQualifiedName.view() );
        if ( pSource == nullptr )
            return;
        unique_ptr<EnumEditorMetadata> pMetadata = make_unique<EnumEditorMetadata>();
        pSource->fill( *pMetadata );
        info._pEditor                         = pMetadata.get();
        unique_ptr<EnumEditorMetadata>& pSlot = _mapEnumEditorMetadata[info._fullyQualifiedName];
        if ( pSlot != nullptr )
            _listRetiredEnumEditorMetadata.push_back( std::move( pSlot ) );
        pSlot = std::move( pMetadata );
    }

    void TypeRegistry::registerPendingTypes( TypeRegistrar* pClassHead, EnumRegistrar* pEnumHead )
    {
        // 프로파일 구간은 부르는 쪽(`engine::registerModuleTypes` 의 `Reflection.registerModuleTypes`)이 연다. 프로파일러는 Engine 이라 반사 몸통이 열지 못한다.
        // 감시 값: 배치 하나의 등록 시간과 수(서술자 표에서 리플렉션 정보를 짓는 몫).
        Stopwatch batchTimer;
        uint32    classCount = 0;
        uint32    enumCount  = 0;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            ++_batchDepth;
        }
        TypeRegistrar* pCurrentClass = pClassHead;
        while ( pCurrentClass != nullptr )
        {
            registerType( pCurrentClass->_pGetDesc() );
            ++classCount;
            pCurrentClass = pCurrentClass->_pNext;
        }

        EnumRegistrar* pCurrentEnum = pEnumHead;
        while ( pCurrentEnum != nullptr )
        {
            registerEnum( pCurrentEnum->_pGetDesc() );
            ++enumCount;
            pCurrentEnum = pCurrentEnum->_pNext;
        }

        // 이 배치의 마지막 삽입까지 끝난 지금, 바뀐 타입과 그 자손의 캐시를 한 번에 다시 짓는다. 여기는 아직 단일 스레드다.
        vector<TypeInfo*> listAffected;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            --_batchDepth;
            if ( _batchDepth == 0 )
            {
                collectAffectedLocked( _uniqueBatchRoot, listAffected );
                relinkAffectedLocked( listAffected );
                _uniqueBatchRoot.clear();
            }
        }
        rebuildAffected( listAffected );
        if ( classCount + enumCount > 0 )
        {
            SW_LOG_INFO_ID( "Reflection.RegisterBatchTime", "Registered %# type(s) and %# enum(s) in %# ms (relinked %#).", classCount, enumCount,
                            batchTimer.getElapsed().toSeconds() * constant::time::kMillisecondsPerSecond, static_cast<uint32>( listAffected.size() ) );
        }
    }

    TypeInfo* TypeRegistry::findTypeLocked( const hashed_string& nameOrFqn, const bool bIncludeDead ) const
    {
        auto it = _mapFqnToClassType.find( nameOrFqn );
        if ( it == _mapFqnToClassType.end() )
        {
            const auto aliasIt = _mapAliasToFqn.find( nameOrFqn );
            if ( aliasIt == _mapAliasToFqn.end() )
                return nullptr;
            it = _mapFqnToClassType.find( aliasIt->second );
            if ( it == _mapFqnToClassType.end() )
                return nullptr;
        }
        return bIncludeDead || it->second->isAlive() ? it->second.get() : nullptr;
    }

    void TypeRegistry::collectAffectedLocked( const unordered_set<const TypeInfo*>& uniqueRoot, vector<TypeInfo*>& outListType ) const
    {
        if ( uniqueRoot.empty() )
            return;
        for ( const auto& [fqn, pInfo] : _mapFqnToClassType )
        {
            (void)fqn;
            if ( pInfo->isAlive() == false )
                continue;
            // 부모 이름을 따라 올라가며 바뀐 타입을 만나는지 본다. 묘비도 따라간다(해제가 내려가는 타입의 자손을 찾는다). 순환은 깊이 상한에서 끊긴다.
            const TypeInfo* pCurrent  = pInfo.get();
            bool            bAffected = ContainerUtil::contains( uniqueRoot, pCurrent );
            for ( uint32 depth = 0; bAffected == false && depth < constant::reflection::kMaxParentChainDepth && pCurrent->_parentFQN.empty() == false; ++depth )
            {
                pCurrent = findTypeLocked( pCurrent->_parentFQN, true );
                if ( pCurrent == nullptr )
                    break;
                bAffected = ContainerUtil::contains( uniqueRoot, pCurrent );
            }
            if ( bAffected )
                outListType.push_back( pInfo.get() );
        }
    }

    void TypeRegistry::relinkAffectedLocked( const vector<TypeInfo*>& listType ) const
    {
        // 부모 링크와 조상 표는 이 독점 잠금 안에서 새 값으로 바로 바꾼다 — 비웠다가 잠금 밖에서 다시 찾던 틈에 읽기가 끊긴 사슬을 보거나,
        // 읽기가 표를 함께 지어 낡은 사슬로 덮을 수 있었다. 쓰는 쪽이 잠금으로 하나뿐이고 읽기(캐스트)는 원자값만 본다.
        // 언리얼(`UStruct::ReinitializeBaseChainArray` 는 링크 때 쓰기 쪽이 짓고 `IsChildOf` 는 읽기만) · Godot(`ClassDB` 쓰기 잠금 안에서 상속 기록)과 같은 자리다.
        for ( TypeInfo* pType : listType )
        {
            const TypeInfo* pParent = pType->_parentFQN.empty() ? nullptr : findTypeLocked( pType->_parentFQN, false );
            pType->linkParentType( pParent );
        }
        // 표는 부모 링크가 모두 바뀐 뒤에 짓는다. 표는 사슬 끝까지 따라가고, 사슬 걷기(`getParentType`)는 레지스트리 타입에서 잠그지 않는다.
        for ( const TypeInfo* pType : listType )
        {
            pType->clearAncestorDisplay();
            (void)pType->computeAncestorDisplay();
        }
        // 상속 목록도 이 잠금 안에서 새 판으로 바꿔 끼운다(`TypeInheritedPropertySlot`) — 해제하는 모듈의 프로퍼티를 가리키던 옛 판은 모듈이 살아 있는 지금 물러난다.
        // 예전에는 여기서 비우고 잠금 밖에서 같은 벡터를 다시 채워, 그 틈에 다른 스레드의 조회가 "짓지 않았다" 로 멈추거나 반쯤 찬 목록을 읽었다(모듈 로드가
        // 단일 스레드라는 가정에 기댔다). 짓기는 레지스트리를 다시 잠그지 않는다 — 사슬 걷기는 위에서 바꾼 링크만 읽는다.
        for ( TypeInfo* pType : listType )
        {
            pType->rebuildDerivedCaches();
        }
        // 판정(세이브 옵트인, 검증 함수 유무, POD)도 이 잠금 안에서 모든 상속 목록을 지은 뒤 구한다 — 검증 판정이 칸 타입의 목록을 재귀로 읽는다.
        // 예전에는 잠금 밖에서 구해 새로 올라온 타입이 판정 없이 보이는 틈이 있었고, 두 쓰기가 같은 타입의 판정 비트를 겹쳐 썼다. 칸 타입은 잠그지 않는 조회로 찾는다.
        const TypeResolver resolver{ this, &TypeRegistry::findAliveTypeLocked };
        for ( TypeInfo* pType : listType )
        {
            pType->computeDerivedFlags( resolver );
        }
        _inheritedCacheInvalidations.fetch_add( listType.size(), std::memory_order_relaxed );
    }

    const TypeInfo* TypeRegistry::findAliveTypeLocked( const void* pContext, const hashed_string& name )
    {
        return static_cast<const TypeRegistry*>( pContext )->findTypeLocked( name, false );
    }

    void TypeRegistry::rebuildAffected( const vector<TypeInfo*>& listType ) const
    {
        // 부모 링크 · 조상 표 · 상속 목록 · 판정은 잠금 안에서 이미 바꿨다(`relinkAffectedLocked`). 여기는 잠금 밖에서만 할 수 있는 것 — 로그다.
        for ( const TypeInfo* pType : listType )
        {
            if ( pType->_parentFQN.empty() == false && pType->getTypeChain().isLoop() )
                SW_LOG_ERROR_ID( "Reflection.ParentChainLoop", "Reflection parent chain loops at '%#' - returning own properties only.", pType->_fullyQualifiedName.c_str() );
        }
        reportFieldNameHashClashes( listType );
        TypeRegistryInternal::reportInterfaceProblems( listType );
    }

    void TypeRegistry::reportFieldNameHashClashes( const vector<TypeInfo*>& listType )
    {
        // 바이너리는 필드를 이름의 32 비트 해시로 싣고 상속 포함 목록에서 그 해시로 찾는다(`findPropertyIndexByNameHash`). 같은 해시의 두 이름은 저장된 값이
        // 어느 필드로 읽힐지 정하지 못한다 — 공용 충돌 검사 색인으로 등록 때 오류로 바꾼다. 옛 이름(별칭)도 같은 해시 공간이다.
        for ( const TypeInfo* pType : listType )
        {
            NameHashIndex<uint32> index;
            string                clash;
            const auto            assignName = [&index, &clash]( const hashed_string& name )
            {
                if ( name.empty() || clash.empty() == false )
                    return;
                const expected<void> assigned = index.assign( name.view(), name.getHash() );
                if ( assigned.has_value() == false )
                    clash = string( assigned.error().detail() );
            };
            const PropertyListView listProp = pType->getPropertiesWithBase();
            for ( const PropertyInfo& prop : listProp )
            {
                assignName( prop._name );
            }
            for ( const PropertyInfo& prop : listProp )
            {
                for ( const hashed_string& alias : prop._listAlias )
                {
                    assignName( alias );
                }
            }
            // 지운 필드 이름(`REFLECT( RemovedField = … )`, 사슬의 모든 타입)은 옛 세이브에 그 해시로 남아 있다. 지금 이름 · 옛 이름이 그 이름을 다시 쓰거나 해시가 같으면
            // 옛 값이 새 필드로 읽힌다 — 같은 철자도 충돌이다(언리얼 CoreRedirects 의 지운 프로퍼티와 같은 자리). 형식 판을 올리지 않고 이 틈을 닫는다.
            for ( const TypeInfo* pDeclaring : pType->getTypeChain() )
            {
                for ( const hashed_string& removed : pDeclaring->_listRemovedField )
                {
                    if ( removed.empty() == false && clash.empty() && index.find( removed.getHash() ) != nullptr )
                    {
                        StringBuilder<constant::buffer::kMax256> removedClash;
                        removedClash.appendFormat( "%# (a removed field) and a current field or alias", removed.c_str() );
                        clash = string( removedClash.view() );
                    }
                }
            }
            if ( clash.empty() == false )
            {
                SW_LOG_ERROR_ID( "Reflection.FieldNameHashClash", "%#: field names '%#' share a 32-bit name hash - binary saves record fields by that hash and cannot tell them apart; rename one",
                                 pType->_fullyQualifiedName.c_str(), clash.c_str() );
            }
        }
    }

    string TypeRegistry::describeType( const hashed_string& nameOrFqn ) const
    {
        const TypeInfo* pType = findType( nameOrFqn );
        if ( pType == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "TYPE '%#' is not registered (no REFLECT, its module is not loaded, or a typo)\n", nameOrFqn.c_str() );
            return string( missing.view() );
        }

        // 부모 체인은 기반부터 찍으려고 모은다. 찾을 수 없는 부모 이름도 그대로 적는다(부모가 늦게 등록된 경우가 여기서 보인다).
        vector<const TypeInfo*> listChain;
        hashed_string           unresolvedParent;
        for ( const TypeInfo* pCurrent = pType; pCurrent != nullptr && listChain.size() < 64; )
        {
            listChain.push_back( pCurrent );
            if ( pCurrent->_parentFQN.empty() )
                break;
            const TypeInfo* pParent = findType( pCurrent->_parentFQN );
            if ( pParent == nullptr )
                unresolvedParent = pCurrent->_parentFQN;
            pCurrent = pParent;
        }

        StringBuilder<constant::buffer::kMax8192> out;
        out.appendFormat( "TYPE %# (module %#, %# bytes%#)\n", pType->_fullyQualifiedName.c_str(),
                          pType->_moduleName.empty() ? "?" : pType->_moduleName.c_str(), static_cast<uint64>( pType->_size ),
                          pType->isAlive() ? "" : ", module unloaded" );
        if ( listChain.size() > 1 )
        {
            out.append( "  parents: " );
            for ( size_t chainIndex = 1; chainIndex < listChain.size(); ++chainIndex )
            {
                out.appendFormat( "%#%#", chainIndex == 1 ? "" : " -> ", listChain[chainIndex]->_fullyQualifiedName.c_str() );
            }
            out.append( "\n" );
        }
        if ( unresolvedParent.empty() == false )
        {
            out.appendFormat( "  parent '%#' is not registered (not reflected, or its module is not loaded) - nothing it declares is listed\n",
                              unresolvedParent.c_str() );
        }

        for ( size_t chainIndex = listChain.size(); chainIndex-- > 0; )
        {
            const TypeInfo& level = *listChain[chainIndex];
            out.appendFormat( "  [%#]\n", level._fullyQualifiedName.c_str() );
            for ( const PropertyInfo& prop : level._listProperty )
            {
                out.appendFormat( "    PROPERTY %# : %#", prop._name.c_str(), prop._typeName.c_str() );
                if ( prop._bIsBitField == SW_TRUE )
                    out.appendFormat( "  @byte %# mask 0x%# (bit field)", static_cast<uint64>( prop.getOffset() ), Fmt( static_cast<uint32>( prop.getBitMask() ), Format().hex() ) );
                else if ( prop._pValueAccessor != nullptr )
                    out.append( "  @accessor" );
                else
                    out.appendFormat( "  @offset %#", static_cast<uint64>( prop.getOffset() ) );
                if ( prop._bIsContainer == SW_TRUE )
                {
                    out.appendFormat( "  [%# element=%#%#%#]", toString( prop._containerKind ), prop._elementTypeName.c_str(),
                                      prop._keyTypeName.empty() ? "" : " key=", prop._keyTypeName.c_str() );
                }
                if ( prop._metadata->_bHasMinRange == SW_TRUE )
                    out.appendFormat( "  Min=%#", prop._metadata->_minRange );
                if ( prop._metadata->_bHasMaxRange == SW_TRUE )
                    out.appendFormat( "  Max=%#", prop._metadata->_maxRange );
                if ( prop._metadata->_maxCount != 0 )
                    out.appendFormat( "  MaxCount=%#", prop._metadata->_maxCount );
                if ( prop._metadata->_defaultValue.empty() == false )
                    out.appendFormat( "  Default=\"%#\"", prop._metadata->_defaultValue.c_str() );
                const pair<bool, const utf8*> arrFlag[] = {
                    {    prop._metadata->_bReadOnly != SW_FALSE,     "ReadOnly"},
                    {   prop._metadata->_bTransient != SW_FALSE,    "Transient"},
                    {prop._metadata->_bXMLAttribute != SW_FALSE, "XMLAttribute"},
                    {   prop._metadata->_bAssetPath != SW_FALSE,    "AssetPath"},
                    { prop._metadata->_bSkipIfEmpty != SW_FALSE,  "SkipIfEmpty"},
                    {    prop._metadata->_bRequired != SW_FALSE,     "Required"},
                    {  prop._metadata->_bInheritKey != SW_FALSE,   "InheritKey"},
                    {prop._metadata->_bRuntimeState != SW_FALSE, "RuntimeState"},
                };
                for ( const auto& [bSet, pFlagName] : arrFlag )
                {
                    if ( bSet )
                        out.appendFormat( "  [%#]", pFlagName );
                }
                for ( const hashed_string& alias : prop._listAlias )
                {
                    out.appendFormat( "  alias=%#", alias.c_str() );
                }
                out.append( "\n" );
            }
            for ( const FunctionInfo& method : level._listMethod )
            {
                out.appendFormat( "    FUNCTION %#(", method._name.c_str() );
                ReflectionInternal::appendParameterList( out, method._listParameter );
                out.appendFormat( ") -> %#\n", method._returnTypeName.empty() ? "void" : method._returnTypeName.c_str() );
            }
            for ( const EventInfo& event : level._listEvent )
            {
                out.appendFormat( "    EVENT %#(", event._name.c_str() );
                ReflectionInternal::appendParameterList( out, event._listParameter );
                out.append( ")\n" );
            }
        }
        return string( out.view() );
    }

    string TypeRegistry::describeEnum( const hashed_string& nameOrFqn ) const
    {
        const EnumInfo* pEnum = findEnum( nameOrFqn );
        if ( pEnum == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "ENUM '%#' is not registered (no ENUM(), its module is not loaded, or a typo)\n", nameOrFqn.c_str() );
            return string( missing.view() );
        }

        StringBuilder<constant::buffer::kMax4096> out;
        out.appendFormat( "ENUM %# (module %#, %# bytes, %#%#)\n", pEnum->_fullyQualifiedName.c_str(),
                          pEnum->_moduleName.empty() ? "?" : pEnum->_moduleName.c_str(), static_cast<uint32>( pEnum->_size ),
                          pEnum->_bIsSigned != SW_FALSE ? "signed" : "unsigned", pEnum->_bIsBitFlag != SW_FALSE ? ", Flags" : "" );
        // 값 순으로 정렬한다. 이름은 밀집 해시라 등록 순서가 남지 않는다.
        vector<pair<int64, const utf8*>> listEntry;
        for ( const auto& [value, name] : pEnum->_mapValueToName )
        {
            listEntry.emplace_back( value, name.toString().data() ); // 열거자 None 은 빈 이름이라 표시 글로
        }
        VectorUtil::sort( listEntry, []( const auto& lhs, const auto& rhs )
        { return lhs.first < rhs.first; } );
        for ( const auto& [value, pName] : listEntry )
        {
            out.appendFormat( "  %# = %#\n", pName, value );
        }
        if ( pEnum->_bHasInvalid != SW_FALSE )
            out.appendFormat( "  (Invalid = %#)\n", pEnum->_invalidValue );
        if ( pEnum->_bHasCount != SW_FALSE )
            out.appendFormat( "  (Count = %#)\n", pEnum->_countValue );
        return string( out.view() );
    }

    void TypeRegistry::populateLookupCaches() const
    {
        vector<TypeInfo*> listType;
        {
            UniqueLock<shared_mutex> lock{ _mutex };
            listType.reserve( _mapFqnToClassType.size() );
            for ( const auto& [fqn, pInfo] : _mapFqnToClassType )
            {
                (void)fqn;
                if ( pInfo->isAlive() )
                    listType.push_back( pInfo.get() );
            }
            relinkAffectedLocked( listType );
        }
        // 로그는 잠금 밖에서 남긴다(링크 · 상속 목록 · 판정은 위 잠금 안에서 바꿨다) — 리스너가 레지스트리를 다시 물어도 멈추지 않게.
        rebuildAffected( listType );
    }

    Subscription TypeRegistry::subscribeModuleUnloading( const ModuleUnloadingDelegate& delegate )
    {
        return _moduleUnloading.add( delegate );
    }

    void TypeRegistry::publishModuleUnloading( string_view moduleName )
    {
        _moduleUnloading.broadcast( moduleName );
    }

    Subscription TypeRegistry::subscribeModuleTypesRegistered( const ModuleUnloadingDelegate& delegate )
    {
        return _moduleTypesRegistered.add( delegate );
    }

    void TypeRegistry::publishModuleTypesRegistered( string_view moduleName )
    {
        _moduleTypesRegistered.broadcast( moduleName );
    }

    Subscription TypeRegistry::subscribeModuleObjectsDetached( const ModuleUnloadingDelegate& delegate )
    {
        return _moduleObjectsDetached.add( delegate );
    }

    void TypeRegistry::publishModuleObjectsDetached( string_view moduleName )
    {
        _moduleObjectsDetached.broadcast( moduleName );
    }

    void TypeRegistry::unregisterTypesByModule( string_view moduleName )
    {
        UniqueLock<shared_mutex> lock{ _mutex };
        hashed_string            hashModule( moduleName.data(), static_cast<uint32>( moduleName.size() ) );

        // 내려가는 타입의 자손(다른 모듈)을 묘비로 바꾸기 전에 찾는다 — 그 자손만 상속 캐시(내려가는 모듈의 접근자를 가리킨다)를 버리고 다시 짓는다.
        unordered_set<const TypeInfo*> uniqueUnloading;
        for ( const auto& [fqn, pInfo] : _mapFqnToClassType )
        {
            (void)fqn;
            if ( pInfo->_moduleName == hashModule && pInfo->isAlive() )
                uniqueUnloading.insert( pInfo.get() );
        }
        vector<TypeInfo*> listAffected;
        collectAffectedLocked( uniqueUnloading, listAffected );
        (void)VectorUtil::removeIf( listAffected, [&]( const TypeInfo* pType )
        { return ContainerUtil::contains( uniqueUnloading, pType ); } );

        // 지우지 않고 묘비를 남긴다. 밖에서 가진 포인터(`TypeLookupCache` 의 정적 슬롯, 다른 모듈 타입의 부모 포인터)가
        // 허공을 가리키지 않도록 객체는 그 자리에 둔다. `findType` 은 해제된 타입을 nullptr 로 답하고, 같은 FQN 이
        // 다시 로드되면 새 객체가 서고 묘비는 물러난 판으로 남는다(`registerClass`).
        for ( auto& [fqn, pInfo] : _mapFqnToClassType )
        {
            (void)fqn;
            if ( pInfo->_moduleName != hashModule )
                continue;
            // 내용은 지금 비운다. 모듈 코드를 가리키는 델리게이트를 모듈이 언로드된 뒤에 파괴하면 안 된다.
            pInfo->clearContent();
            pInfo->_castHeader._bAlive.store( SW_FALSE, std::memory_order_release );
        }
        // 다시 등록되어 물러난 옛 판도 같은 까닭으로 지금 비운다(객체는 레지스트리가 사는 동안 남는다). 이미 비운 판(묘비였던 판)은 건너뛴다 — 비울 때마다 빈 상속 판이 하나씩 쌓인다.
        for ( const unique_ptr<TypeInfo>& pRetired : _listRetiredClassType )
        {
            const bool bHoldsContent = pRetired->_destroyInstance != nullptr || pRetired->_listProperty.empty() == false || pRetired->_listMethod.empty() == false ||
                                       pRetired->_listEvent.empty() == false;
            if ( pRetired->_moduleName == hashModule && bHoldsContent )
                pRetired->clearContent();
        }

        // 사라진 타입을 가리키던 별칭도 같이 정리한다. 남겨 두면 조회가 빈 항목을 따라가 nullptr 를 반환한다.
        for ( auto it = _mapAliasToFqn.begin(); it != _mapAliasToFqn.end(); )
        {
            const auto typeIt = _mapFqnToClassType.find( it->second );
            if ( typeIt == _mapFqnToClassType.end() || typeIt->second->isAlive() == false )
                it = _mapAliasToFqn.erase( it );
            else
                ++it;
        }

        // enum 은 이름만 정리한다. 객체는 `_mapFqnToEnum` 에 남는다(묘비). 반환한 포인터가 허공을 가리키지 않고, 다시 로드되면 그 위치에 덮어쓴다.
        // 묘비의 이름 목록(`_listDenseName`, `_mapValueToName`)은 `EnumInfo` 가 가진 intern 된 이름이라 모듈 해제와 무관하게 그대로 둔다.
        for ( auto it = _mapNameToEnum.begin(); it != _mapNameToEnum.end(); )
        {
            if ( it->second->_moduleName == hashModule )
                it = _mapNameToEnum.erase( it );
            else
                ++it;
        }

        // 남은 이름으로 해시 표를 다시 짓는다(지운 이름의 해시가 비어 다른 이름이 쓸 수 있다).
        _wireTypeNameIndex.clear();
        string wireNameClash;
        for ( const auto& [fqn, pInfo] : _mapFqnToClassType )
        {
            if ( pInfo->isAlive() == false )
                continue;
            const hashed_string canonicalName = pInfo->_name.empty() == false ? pInfo->_name : pInfo->_fullyQualifiedName;
            assignWireTypeNameLocked( fqn, canonicalName, WireTypeKind::Class, wireNameClash );
        }
        for ( const auto& [alias, fqn] : _mapAliasToFqn )
        {
            const auto typeIt = _mapFqnToClassType.find( fqn );
            if ( typeIt == _mapFqnToClassType.end() )
                continue;
            const TypeInfo&     info          = *typeIt->second;
            const hashed_string canonicalName = info._name.empty() == false ? info._name : info._fullyQualifiedName;
            assignWireTypeNameLocked( alias, canonicalName, WireTypeKind::Class, wireNameClash );
        }
        for ( const auto& [name, pEnumInfo] : _mapNameToEnum )
        {
            assignWireTypeNameLocked( name, pEnumInfo->_fullyQualifiedName, WireTypeKind::Enum, wireNameClash );
        }
        for ( const hashed_string& retiredName : _listRetiredTypeName )
        {
            assignWireTypeNameLocked( retiredName, hashed_string{}, WireTypeKind::Retired, wireNameClash );
        }
        // 자손의 부모 포인터는 해제된 부모를 가리킨다. 이름으로 다시 찾아 바꾼다(해제된 타입은 찾지 못해 사슬은 거기서 끝난다).
        // 상속 목록은 내려가는 모듈의 프로퍼티를 가리킨다 — 모듈이 아직 살아 있는 지금 버린다(`clearContent` 와 같은 이유).
        relinkAffectedLocked( listAffected );
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
        lock.unlock();
        rebuildAffected( listAffected );
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
    }

    void TypeRegistry::registerTypeAlias( const utf8* pAliasName, const utf8* pCanonicalName )
    {
        if ( pAliasName == nullptr || pCanonicalName == nullptr )
            return;
        if ( StringUtil::equals( pAliasName, pCanonicalName ) )
            return;

        UniqueLock<shared_mutex> lock{ _mutex };

        // pCanonicalName 자체가 짧은 이름(별칭)일 수 있으므로 FQN 까지 한 번 더 따라간다.
        hashed_string canonicalKey{ pCanonicalName };
        const auto    directIt = _mapFqnToClassType.find( canonicalKey );
        if ( directIt == _mapFqnToClassType.end() || directIt->second->isAlive() == false )
        {
            const auto redirectIt = _mapAliasToFqn.find( canonicalKey );
            if ( redirectIt == _mapAliasToFqn.end() )
                return;
            canonicalKey = redirectIt->second;
        }

        const auto typeIt = _mapFqnToClassType.find( canonicalKey );
        if ( typeIt == _mapFqnToClassType.end() || typeIt->second->isAlive() == false )
            return;

        // insert_or_assign: 핫 리로드로 다시 등록할 때 옛 별칭이 남지 않게 한다.
        const TypeInfo&     stored        = *typeIt->second;
        const hashed_string canonicalName = stored._name.empty() == false ? stored._name : stored._fullyQualifiedName;
        const hashed_string aliasHash{ pAliasName };

        // 별칭이 이미 다른 살아 있는 타입을 가리키면 덮지 않는다 — 예전에는 조용히 덮어, 그 옛 이름으로 저장된 씬 · 세이브가 다른 타입으로 풀렸다.
        // 같은 타입으로 다시 거는 것(핫 리로드)과 내려간 타입(묘비)의 이름을 이어받는 것은 그대로 받는다.
        const auto previousAliasIt = _mapAliasToFqn.find( aliasHash );
        if ( previousAliasIt != _mapAliasToFqn.end() && previousAliasIt->second != canonicalKey )
        {
            const auto previousTypeIt = _mapFqnToClassType.find( previousAliasIt->second );
            if ( previousTypeIt != _mapFqnToClassType.end() && previousTypeIt->second->isAlive() )
            {
                const hashed_string previousFqn = previousAliasIt->second;
                lock.unlock();
                SW_LOG_ERROR_ID( "Reflection.TypeAliasConflict", "Type alias '%#' already names the live type '%#' - refused to point it at '%#'; rename one of the aliases",
                                 pAliasName, previousFqn.c_str(), canonicalKey.c_str() );
                return;
            }
        }

        _mapAliasToFqn.insert_or_assign( aliasHash, canonicalKey );
        string wireNameClash;
        assignWireTypeNameLocked( aliasHash, canonicalName, WireTypeKind::Class, wireNameClash );
        // 별칭이 생기면 같은 이름의 답이 nullptr 에서 타입으로 바뀔 수 있다.
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );

        const string qualified = ReflectionInternal::qualifyAliasWithNamespace( pAliasName, pCanonicalName );
        if ( qualified.empty() == false )
        {
            const hashed_string qualifiedHash{ qualified.c_str() };
            _mapAliasToFqn.insert_or_assign( qualifiedHash, canonicalKey );
            assignWireTypeNameLocked( qualifiedHash, canonicalName, WireTypeKind::Class, wireNameClash );
        }

        // 옛 이름을 부모로 적은 타입이 이제 이 타입에 이어진다 — 그 자손을 다시 짓는다(배치 안이면 배치 끝이).
        vector<TypeInfo*> listAffected;
        if ( _batchDepth != 0 )
        {
            _uniqueBatchRoot.insert( &stored );
        }
        else
        {
            collectAffectedLocked( unordered_set<const TypeInfo*>{ &stored }, listAffected );
            relinkAffectedLocked( listAffected );
        }
        lock.unlock();
        rebuildAffected( listAffected );
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
    }

    void TypeRegistry::registerEnumAlias( const utf8* pAliasName, const utf8* pCanonicalName )
    {
        if ( pAliasName == nullptr || pCanonicalName == nullptr )
            return;
        if ( StringUtil::equals( pAliasName, pCanonicalName ) )
            return;

        UniqueLock<shared_mutex> lock{ _mutex };
        auto                     it = _mapNameToEnum.find( hashed_string( pCanonicalName ) );
        if ( it == _mapNameToEnum.end() )
            return;

        // 별칭은 같은 객체를 가리킨다(복사본이면 다시 등록된 열거자를 못 본다).
        EnumInfo* const     pEnumInfo = it->second;
        const hashed_string aliasName{ pAliasName };

        // 타입 별칭과 같은 규칙: 이 이름이 이미 다른 열거형을 가리키면 덮지 않는다. 덮으면 그 옛 이름으로 저장된 값이 다른 열거형으로 풀린다.
        // 내리는 모듈의 이름은 이 표에서 지우므로(`unregisterTypesByModule`) 남은 항목은 살아 있다. 같은 FQN 으로 다시 거는 것(핫 리로드)은 받는다.
        const auto previousIt = _mapNameToEnum.find( aliasName );
        if ( previousIt != _mapNameToEnum.end() && previousIt->second->_fullyQualifiedName != pEnumInfo->_fullyQualifiedName )
        {
            const hashed_string previousFqn = previousIt->second->_fullyQualifiedName;
            lock.unlock();
            SW_LOG_ERROR_ID( "Reflection.EnumAliasConflict", "Enum alias '%#' already names the enum '%#' - refused to point it at '%#'; rename one of the aliases",
                             pAliasName, previousFqn.c_str(), pCanonicalName );
            return;
        }

        string wireNameClash;
        _mapNameToEnum.insert_or_assign( aliasName, pEnumInfo );
        assignWireTypeNameLocked( aliasName, pEnumInfo->_fullyQualifiedName, WireTypeKind::Enum, wireNameClash );

        const string qualified = ReflectionInternal::qualifyAliasWithNamespace( pAliasName, pCanonicalName );
        if ( qualified.empty() == false )
        {
            const hashed_string qualifiedName{ qualified.c_str() };
            _mapNameToEnum.insert_or_assign( qualifiedName, pEnumInfo );
            assignWireTypeNameLocked( qualifiedName, pEnumInfo->_fullyQualifiedName, WireTypeKind::Enum, wireNameClash );
        }
        // 별칭이 생기면 같은 이름의 답이 nullptr 에서 열거형으로 바뀔 수 있다(타입 별칭과 같은 규칙).
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
    }

    const TypeInfo* TypeRegistry::findType( const hashed_string& nameOrFqn ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };

        // 해제된 타입(모듈 해제, 묘비)은 없는 것으로 답한다. 객체는 남아 있어도 이름 조회는 살아 있는 것만 반환한다.
        const auto it = _mapFqnToClassType.find( nameOrFqn );
        if ( it != _mapFqnToClassType.end() )
            return it->second->isAlive() ? it->second.get() : nullptr;

        const auto aliasIt = _mapAliasToFqn.find( nameOrFqn );
        if ( aliasIt == _mapAliasToFqn.end() )
            return nullptr;

        const auto canonicalIt = _mapFqnToClassType.find( aliasIt->second );
        if ( canonicalIt == _mapFqnToClassType.end() || canonicalIt->second->isAlive() == false )
            return nullptr;
        return canonicalIt->second.get();
    }

    const atomic<uint32>& getTypeTableGenerationCounter()
    {
        return s_typeTableGeneration;
    }

    const TypeInfo* TypeLookupCache::findSlow( const utf8* pFqn ) const
    {
        return findSlow( hashed_string{ pFqn } );
    }

    const TypeInfo* TypeLookupCache::findSlow( const hashed_string& fqn ) const
    {
        // 레지스트리가 아직 없으면 칸을 건드리지 않고 nullptr 를 반환한다(다음 호출이 다시 본다).
        const TypeRegistry* const pRegistry = TypeRegistry::findBound();
        if ( pRegistry == nullptr )
            return nullptr;
        // 세대는 찾기 전에 읽는다. 찾는 사이 등록이 끼면 옛 세대가 남아 다음 호출이 다시 찾는다(그 반대는 없다).
        _pGenerationCounter.store( &s_typeTableGeneration, std::memory_order_release );
        const uint32    generation = s_typeTableGeneration.load( std::memory_order_acquire );
        const TypeInfo* pFound     = pRegistry->findType( fqn );
        // 해제된 타입(묘비)은 "없음" 으로 적는다 — 적중 경로(`tryGetCached`)가 `isAlive` 를 보지 않는다. 되살림은 세대를 올려 다시 찾게 한다.
        const TypeInfo* pType = pFound != nullptr && pFound->isAlive() ? pFound : nullptr;
        _slot.set( generation, pType );
        return pType;
    }

    const EnumInfo* TypeRegistry::findEnum( const hashed_string& nameOrFqn ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        auto                           it = _mapNameToEnum.find( nameOrFqn );
        return it != _mapNameToEnum.end() ? it->second : nullptr;
    }

    const EnumInfo* TypeRegistry::findEnumByTypeFqn( const hashed_string& fqn ) const
    {
        const EnumInfo* pInfo = findEnum( fqn );
        if ( pInfo != nullptr )
            return pInfo;
        const utf8* pCstr = fqn.c_str();
        if ( pCstr == nullptr || *pCstr == 0 )
            return nullptr;
        const string_view fqnView{ pCstr };
        const string_view leaf = constant::reflection::getScopeLeaf( fqnView );
        if ( leaf.size() == fqnView.size() )
            return nullptr; // 범위가 없다. 위에서 이미 그 이름으로 찾았다
        return findEnum( hashed_string( leaf.data(), static_cast<uint32>( leaf.size() ) ) );
    }

    hashed_string TypeRegistry::findWireTypeNameByHash( const uint32 nameHash ) const
    {
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        const WireTypeEntry* const     pEntry = _wireTypeNameIndex.find( nameHash );
        return pEntry != nullptr ? pEntry->_name : hashed_string{};
    }

    const utf8* TypeRegistry::enumToString( const hashed_string& enumName, int64 value ) const
    {
        const EnumInfo* pInfo = findEnum( enumName );
        return pInfo != nullptr ? pInfo->valueToCString( value ) : nullptr;
    }

    bool TypeRegistry::hasFlag( const hashed_string& enumName, int64 flags, int64 contains ) const
    {
        const EnumInfo* pInfo = findEnum( enumName );
        if ( pInfo == nullptr || pInfo->_bIsBitFlag == SW_FALSE )
            return false;
        return ( flags & contains ) == contains;
    }

    vector<const TypeInfo*> TypeRegistry::collectAliveTypes() const
    {
        vector<const TypeInfo*>        listType;
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        listType.reserve( _mapFqnToClassType.size() );
        for ( const auto& [fqn, pTypeInfo] : _mapFqnToClassType )
        {
            (void)fqn;
            if ( pTypeInfo->isAlive() )
                listType.push_back( pTypeInfo.get() );
        }
        return listType;
    }

    vector<const EnumInfo*> TypeRegistry::collectEnums() const
    {
        vector<const EnumInfo*>        listEnum;
        ScopedSharedLock<shared_mutex> lock{ _mutex };
        listEnum.reserve( _mapFqnToEnum.size() );
        for ( const auto& [key, pEnumInfo] : _mapNameToEnum )
        {
            if ( key == pEnumInfo->_fullyQualifiedName )
                listEnum.push_back( pEnumInfo );
        }
        return listEnum;
    }

    vector<const TypeInfo*> TypeRegistry::collectDerivedTypes( const TypeInfo* pBaseType ) const
    {
        vector<const TypeInfo*> listResult;
        if ( pBaseType == nullptr )
            return listResult;
        for ( const TypeInfo* pCandidate : collectAliveTypes() )
        {
            if ( pCandidate != pBaseType && pCandidate->isDerivedFrom( pBaseType->_fullyQualifiedName ) )
                listResult.push_back( pCandidate );
        }
        return listResult;
    }

    const utf8* TypeRegistry::enumToStringByTypeFqn( const hashed_string& fqn, const int64 value ) const
    {
        const EnumInfo* pInfo = findEnumByTypeFqn( fqn );
        return pInfo != nullptr ? pInfo->valueToCString( value ) : nullptr;
    }

    bool TypeRegistry::isBitFlagByTypeFqn( const hashed_string& fqn ) const
    {
        const EnumInfo* pInfo = findEnumByTypeFqn( fqn );
        return pInfo != nullptr && pInfo->_bIsBitFlag == SW_TRUE;
    }

    hashed_string TypeRegistry::canonicalTypeName( const hashed_string& nameOrFqn ) const
    {
        const TypeInfo* pInfo = findType( nameOrFqn );
        if ( pInfo == nullptr )
            return nameOrFqn;
        return pInfo->_name.empty() == false ? pInfo->_name : pInfo->_fullyQualifiedName;
    }

    bool TypeRegistry::isType( const hashed_string& nameOrFqn, const hashed_string& canonicalName ) const
    {
        const TypeInfo* pLhs = findType( nameOrFqn );
        const TypeInfo* pRhs = findType( canonicalName );
        if ( pLhs != nullptr && pRhs != nullptr )
            return pLhs->_typeID == pRhs->_typeID;
        return canonicalTypeName( nameOrFqn ) == canonicalTypeName( canonicalName );
    }

    bool TypeRegistry::isType( const hashed_string& nameOrFqn, const utf8* pCanonicalName ) const
    {
        return pCanonicalName != nullptr && isType( nameOrFqn, hashed_string( pCanonicalName ) );
    }

    SW_DEFINE_REGISTRATION_CHAIN( TypeRegistrar::getChain, TypeRegistrar )

    TypeRegistrar::TypeRegistrar( const TypeDesc& ( *pGetDesc )() )
        : _pGetDesc{ pGetDesc }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    SW_DEFINE_REGISTRATION_CHAIN( EnumRegistrar::getChain, EnumRegistrar )

    EnumRegistrar::EnumRegistrar( const EnumInfoDesc& ( *pGetDesc )() )
        : _pGetDesc{ pGetDesc }
        , _pNext{ getChain().pushFront( this ) }
    {
    }
} // namespace sw
