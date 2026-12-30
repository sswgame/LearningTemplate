#include "pch.h"

#include "Foundation/Reflection/TypeRegistry.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/pair.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_set.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/MonotonicClock.h"

#include "Foundation/Reflection/DescAutoRegister.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeLookupCache.h"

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

        struct TypeRegistryInternal
        {
            /** @brief `describeType` 의 인자 목록입니다. `타입 이름 = 기본값` 형태입니다. */
            template <typename TBuilder>
            static void appendParameterList( TBuilder& outValue, const vector<FunctionParameterInfo>& listParameter )
            {
                for ( size_t paramIndex = 0; paramIndex < listParameter.size(); ++paramIndex )
                {
                    const FunctionParameterInfo& parameter = listParameter[paramIndex];
                    outValue.appendFormat( "%#%#", paramIndex == 0 ? "" : ", ", parameter._typeName.c_str() );
                    if ( parameter._name.empty() == false )
                        outValue.appendFormat( " %#", parameter._name.c_str() );
                    if ( parameter.hasDefaultValue() )
                        outValue.appendFormat( " = %#", parameter._defaultValue.c_str() );
                }
            }

            /**
             * @brief 이름 해시가 같은데 값이 다른 열거자 둘을 찾습니다. 없으면 false 입니다.
             * @details 바이너리는 enum 을 열거자 이름 해시로 싣는다(대소문자 무시). 같은 해시의 두 이름(`Red` 와 `RED`, 드물게 FNV 충돌)이 다른 값을
             *          가리키면 저장된 데이터가 어느 쪽으로 읽힐지 정해지지 않는다. 텍스트 읽기도 대소문자를 무시하므로 같은 모호함이다.
             *          같은 값을 가리키는 별칭은 괜찮다. 세 테이블(값 → 이름, 이름 → 값, 옛 이름 리다이렉트)을 모두 본다. 대소문자만 다른 두 이름은 intern 에서 한 이름이 되어 이름 → 값 테이블에는
             *          하나만 남고(뒤의 값이 이긴다), 값 → 이름 테이블에서만 두 값이 같은 이름을 가리킨다.
             */
            [[nodiscard]] static bool tryGetNameHashClash( const EnumInfo& info, hashed_string& outFirstName, int64& outFirstValue, hashed_string& outSecondName,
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
             * @brief 정규 이름의 네임스페이스를 alias 앞에 붙입니다.
             * @details REFLECT(Alias=Foo) 는 리프 이름만 적으므로, registerClass 가 정규 이름과 리프를
             *          모두 등록하는 것과 맞추려면 별칭도 정규 이름 형태를 함께 등록해야 합니다.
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

            /** @brief @p suffix 가 @p name 과 같거나 @p name 의 뒤쪽 범위 마디(`b::C` 는 `a::b::C` 의)이면 true 입니다. */
            static bool isScopeSuffix( const string_view name, const string_view suffix )
            {
                if ( suffix.size() > name.size() || name.substr( name.size() - suffix.size() ) != suffix )
                    return false;
                const string_view head = name.substr( 0, name.size() - suffix.size() );
                return head.empty() || StringUtil::endsWith( head, constant::reflection::kScopeDelimiter );
            }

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
                    TypeInfo::InterfaceTable merged;
                    for ( const TypeInfo* pDeclaring : pType->getTypeChain() )
                    {
                        for ( const TypeInfo::InterfaceTable::Entry& entry : pDeclaring->_ownInterfaces )
                        {
                            if ( merged.find( entry._interfaceName ) != nullptr )
                            {
                                SW_LOG_ERROR_ID( "Reflection.InterfaceExportedTwice", "'%#' exports interface '%#' twice (through '%#') - findInterface cannot choose a port; keep one PROPERTY( Interface ) port in the chain",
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

            /** @brief @p pSlot 의 옛 판을 @p listRetired 로 물리고 @p pNew 를 넣습니다. 옛 판을 가리키는 포인터가 레지스트리가 사는 동안 유효하게 남는다. */
            template <typename T>
            static void replaceRetiring( unique_ptr<T>& pSlot, unique_ptr<T> pNew, vector<unique_ptr<T>>& listRetired )
            {
                if ( pSlot != nullptr )
                    listRetired.push_back( std::move( pSlot ) );
                pSlot = std::move( pNew );
            }

            /** @brief @p listInfo 의 항목마다 @p mapEditor 에서 같은 키(@p getKey)의 에디터 메타데이터를 찾아 잇습니다. */
            template <typename TList, typename TMap, typename TKeyOf>
            static void linkEditorMetadata( TList& listInfo, TMap& mapEditor, TKeyOf getKey )
            {
                for ( auto& info : listInfo )
                {
                    const auto iter = mapEditor.find( getKey( info ) );
                    if ( iter != mapEditor.end() )
                        info._metadata.edit()._pEditor = &iter->second;
                }
            }

            /** @brief @p listType 의 칸이 기반 형식의 칸과 이름 · 옛 이름 · 속성 이름(`PropertyInfo::getAttributeName`)이 같으면 오류를 남깁니다(잠금 밖, 상속 목록을 지은 뒤). */
            static void reportHiddenBaseProperties( const vector<TypeInfo*>& listType )
            {
                // 상속 목록은 같은 이름의 기반 칸을 파생 칸으로 바꾼다(`TypeInfo::rebuildDerivedCaches`). 기반 칸은 저장되지 않고 파일의 그 값은 파생 칸으로 읽힌다 —
                // `AreaIndicatorComponent` 의 옛 `_bActive` 가 컴포넌트 활성 칸을 가려 프리팹이 통째로 거절됐다. 언리얼 UHT 도 기반 UPROPERTY 와 같은 이름을 오류로 막는다.
                // C++ 이름이 달라도 속성 이름이 같으면(`_active` 와 기반 `_bActive`) 속성으로 읽는 문서에서 기반 칸이 읽히지 않는다(한 타입 안의 겹침은 파서가 막는다).
                for ( const TypeInfo* pType : listType )
                {
                    const TypeInfo::Chain chain = pType->getTypeChain();
                    if ( chain.isLoop() || chain.size() < 2 )
                        continue;
                    const TypeInfo* const pParent = chain[1];
                    if ( pType->_listProperty.empty() )
                        continue;
                    // 기동 때 모든 형식이 지난다 — 기반 칸의 속성 이름은 형식마다 한 번만 짓는다.
                    const PropertyListView listBaseProperty = pParent->getProperties();
                    vector<string>         listBaseAttribute;
                    listBaseAttribute.reserve( listBaseProperty.size() );
                    for ( const PropertyInfo& baseProp : listBaseProperty )
                    {
                        listBaseAttribute.push_back( baseProp.getAttributeName() );
                    }
                    for ( const PropertyInfo& prop : pType->_listProperty )
                    {
                        if ( pParent->findProperty( prop._name ) != nullptr )
                        {
                            SW_LOG_ERROR_ID( "Reflection.PropertyHidesBase", "%#::%# hides a property of base type %# - the base value is neither saved nor read; rename the derived property",
                                             pType->_fullyQualifiedName.c_str(), prop._name.c_str(), pParent->_fullyQualifiedName.c_str() );
                            continue;
                        }
                        const string attribute = prop.getAttributeName();
                        for ( size_t baseIndex = 0; baseIndex < listBaseAttribute.size(); ++baseIndex )
                        {
                            if ( StringUtil::equals( attribute, listBaseAttribute[baseIndex], TextCase::IgnoreCase ) == false )
                                continue;
                            SW_LOG_ERROR_ID( "Reflection.PropertySharesDataName", "%#::%# 와 기반 형식 %# 의 %# 는 속성 이름이 `%#` 로 같습니다 - 속성으로 읽는 문서에서 기반 칸을 읽지 못합니다. 파생 칸의 이름을 바꾸세요",
                                             pType->_fullyQualifiedName.c_str(), prop._name.c_str(), pParent->_fullyQualifiedName.c_str(), listBaseProperty[baseIndex]._name.c_str(), attribute.c_str() );
                        }
                    }
                }
            }

            /** @brief @p listType 마다 상속 포함 필드 이름 · 옛 이름의 32 비트 해시가 겹치는지 보고 겹치면 오류를 남깁니다(잠금 밖, 상속 목록을 지은 뒤). */
            static void reportFieldNameHashClashes( const vector<TypeInfo*>& listType )
            {
                // 바이너리는 필드를 이름의 32 비트 해시로 싣고 상속 포함 목록에서 그 해시로 찾는다(`findPropertyIndexByNameHash`). 같은 해시의 두 이름은 저장된 값이
                // 어느 필드로 읽힐지 정하지 못한다 — 공용 충돌 검사 map 으로 등록 때 오류로 바꾼다. 옛 이름(별칭)도 같은 해시 공간이다.
                for ( const TypeInfo* pType : listType )
                {
                    NameHashCollisionMap<uint32> mapPropertyName;
                    string                       clash;
                    const auto                   assignName = [&mapPropertyName, &clash]( const hashed_string& name )
                    {
                        if ( name.empty() || clash.empty() == false )
                            return;
                        const expected<void> assigned = mapPropertyName.assign( name.view(), name.getHash() );
                        if ( assigned.has_value() == false )
                            clash = string( assigned.error().detail() );
                    };
                    const PropertyListView listProp = pType->getProperties();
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
                        for ( const hashed_string& removed : pDeclaring->_listRemovedProperty )
                        {
                            const bool bCheckRemoved = removed.empty() == false && clash.empty();
                            if ( bCheckRemoved && mapPropertyName.find( removed.getHash() ) != nullptr )
                            {
                                StringBuilder<constant::buffer::kMax256> removedClash;
                                removedClash.appendFormat( "%# (a removed field) and a current field or alias", removed.c_str() );
                                clash = removedClash.toString();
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
        };

        atomic<uint32> s_typeIDCounter{ 0 }; // 실행 중에만 쓰는 로컬 인덱스(직렬화하지 않으므로 플랫폼과 무관하다)
    } // namespace

    namespace generated
    {
        void forceLinkBuiltinTypes();
    } // namespace generated

    struct TypeRegistry::TypeInvalidationRoots
    {
        unordered_set<const TypeInfo*> _uniqueType;
    };

    TypeRegistry::TypeRegistry()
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
        SubsystemCollection::recordSlotLookup( slot._pOwner ); // 엔진 창구와 같은 초기화 중 의존 검사다. 리플렉션을 의존으로 적지 않은 서브시스템의 초기화가 여기서 잡힌다
        return static_cast<TypeRegistry*>( slot._pBound );
    }

    bool TypeRegistry::isBound()
    {
        return findBound() != nullptr;
    }

    bool TypeRegistry::isBoundRegistry() const
    {
        return findBound() == this;
    }

    bool TypeRegistry::tryFindBoundType( const hashed_string& nameOrFullyQualifiedName, const TypeInfo*& pOutType )
    {
        const TypeRegistry* const pRegistry = findBound();
        pOutType                            = pRegistry != nullptr ? pRegistry->findType( nameOrFullyQualifiedName ) : nullptr;
        return pRegistry != nullptr;
    }

    bool TypeRegistry::tryFindBoundEnum( const hashed_string& fullyQualifiedName, const EnumInfo*& pOutEnum )
    {
        const TypeRegistry* const pRegistry = findBound();
        pOutEnum                            = pRegistry != nullptr ? pRegistry->findEnumByTypeFullyQualifiedName( fullyQualifiedName ) : nullptr;
        return pRegistry != nullptr;
    }

    const TypeInfo* TypeRegistry::findBoundDevReflectType( const hashed_string& fullyQualifiedName )
    {
        const TypeRegistry* const pRegistry = findBound();
        if ( pRegistry == nullptr )
            return nullptr;
        shared_lock<spin_lock> lock{ pRegistry->_mutex };
        return pRegistry->_registeredTypeTable.find( fullyQualifiedName, false );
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
        registerEnumInfo( EnumInfo::createFromDesc( desc ) );
        for ( uint32 index = 0; index < desc._aliasCount; ++index )
        {
            registerEnumAlias( desc._ppAlias[index], desc._pFullyQualifiedName );
        }
    }

    void TypeRegistry::registerClass( TypeInfo&& info )
    {
        // 모듈 이름은 생성 코드가 찍은 것(CMake 가 대상마다 `--module` 로 정한다)이 답이다 - 올리는 쪽 이름으로 덮어쓰지 않는다.
        // 예전에는 올리는 쪽 이름이 이겨, 늦게 올라온 공용 모듈의 타입이 남의 모듈로 등록돼 그 모듈을 내릴 때 함께 사라졌다.
        if ( info._moduleName.empty() )
            FatalFormat::reportFatalError( "Reflected type %# has no module name - its registration was not generated by ReflectionParser --module", info._fullyQualifiedName.c_str() );
        // 범위 검사가 읽지 못하는 칸의 Min · Max · MaxCount 는 아무것도 막지 않는다. 적힌 경계가 지켜지는 것처럼 보이지 않게 등록에서 멈춘다.
        // 잠금 앞에서 본다. 별칭 형식 이름(`int` 등)은 `findBuiltinIndex` 가 이 레지스트리의 `findType` 으로 푸는데, 쓰기 잠금 안이면 같은 `spin_lock` 을 다시 잡아 멈춘다.
        // 에디터 메타데이터(`EditorMetadataTable`)는 범위 칸을 바꾸지 않는다.
        for ( const PropertyInfo& prop : info._listProperty )
        {
            if ( prop.isDeclaredRangeReadable( *this ) == false )
            {
                FatalFormat::reportFatalError( "%#::%# declares Min/Max but the range check cannot read a %# value - drop the range or use a number, time point or vector field",
                                               info._fullyQualifiedName.c_str(), prop._name.c_str(), prop._bIsContainer == SW_TRUE ? prop._container._elementTypeName.c_str() : prop._typeName.c_str() );
            }
            if ( prop.isDeclaredMaxCountReadable( *this ) == false )
            {
                FatalFormat::reportFatalError( "%#::%# declares MaxCount but a %# value has no length to count - MaxCount applies to string, DynamicBitset and container fields only",
                                               info._fullyQualifiedName.c_str(), prop._name.c_str(), prop._typeName.c_str() );
            }
        }

        // 개발 전용 반사 형식은 짧은 이름 · 와이어 이름을 올리지 않는다(`findType` 도 답하지 않는다) — 같은 이름의 데이터 형식을 개발 구성에서만 가리지 않는다.
        const bool          bFoundByName = info.hasFlag( TypeDescFlag::DevReflect ) == false;
        const hashed_string canonicalKey = RegisteredTypeTable::getKey( info );
        const hashed_string shortName    = bFoundByName && info._name != canonicalKey ? info._name : hashed_string{};
        string              wireNameClash;
        hashed_string       shadowedFullyQualifiedName;
        vector<TypeInfo*>   listRebuilt;

        unique_lock<spin_lock> lock{ _mutex };
        _editorMetadataTable.attach( info );
        const TypeInfo* pRetired   = nullptr;
        TypeInfo&       registered = _registeredTypeTable.insert( std::move( info ), pRetired );
        _inheritanceCacheBuilder.removeRetired( pRetired );
        if ( bFoundByName )
            _wireNameTable.assign( canonicalKey, registered.getCanonicalName(), WireNameTable::Category::Class, wireNameClash );
        if ( shortName.empty() == false )
        {
            // 짧은 이름이 이미 다른 살아 있는 타입을 가리키면 겹침이다. 씬, 프리팹, `addComponentByName` 은 짧은 이름으로 찾는다.
            // 나중 것을 거절하고 먼저 것을 둔다(`RegistrationList::add` 와 같은 규칙). 핫 리로드는 옛 이미지의 타입을 내린 뒤(`unregisterTypesByModule` 이 죽은 판으로 두고
            // 이름을 지운다) 새 이미지의 타입을 올리므로, 네임스페이스를 옮긴 새 판도 짧은 이름을 이어받는다(언리얼 핫 리로드의 새 `UClass` 처럼).
            shadowedFullyQualifiedName = _registeredTypeTable.linkAlias( shortName, registered );
            if ( shadowedFullyQualifiedName.empty() )
                _wireNameTable.assign( shortName, registered.getCanonicalName(), WireNameTable::Category::Class, wireNameClash );
        }
        // 테이블이 바뀌었으니 세대를 올린다. 기록해 둔 빈 결과(`TypeLookupCache` 의 미등록, 찾지 못한 부모)를 다음 조회가 다시 찾는다.
        // 그 세대가 이 내용의 세대다 — 다시 등록하면 오래 든 프로퍼티 참조(`PropertyHandle`)가 낡는다.
        registered._contentGeneration = s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel ) + 1;
        // 사슬이 바뀌었을 수 있다 — 재등록은 부모를 바꿀 수 있고, 새 타입은 누군가의 비어 있던 부모일 수 있다. 그 타입과 자손만 다시 잇는다.
        _inheritanceCacheBuilder.markChanged( registered, _registeredTypeTable, listRebuilt );

        // 로그는 잠금 밖에서 남긴다. 리스너가 레지스트리를 다시 물어도 멈추지 않게 하려는 것이다.
        lock.unlock();
        reportInheritanceProblems( listRebuilt );
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
        if ( shadowedFullyQualifiedName.empty() == false )
        {
            SW_LOG_ERROR_ID( "Reflection.TypeShortNameCollision", "Reflected type name '%#' already means %# - %# is reachable only by its full name; short names must be unique "
                                                                  "(scenes, prefabs and addComponentByName look types up by them)",
                             shortName.c_str(), shadowedFullyQualifiedName.c_str(), canonicalKey.c_str() );
        }
    }

    void TypeRegistry::WireNameTable::assign( const hashed_string& key, const hashed_string& wireName, const Category category, string& inoutClash )
    {
        if ( key.empty() )
            return;
        // 같은 해시의 항목이 종류가 다르면(클래스 ↔ enum, 지운 이름) 이름이 같아도 충돌이다 — 예전에는 나중 등록이 조용히 이겼다.
        const Entry* const pExisting = _mapHashToEntry.find( key.getHash() );
        if ( pExisting != nullptr && pExisting->_category != category )
        {
            if ( inoutClash.empty() )
            {
                StringBuilder<constant::buffer::kMax256> clash;
                clash.appendFormat( "%# (already names %#)", key.c_str(), pExisting->_category == Category::Retired ? "a removed type" : pExisting->_name.c_str() );
                inoutClash = clash.toString();
            }
            return;
        }
        const expected<void> assigned = _mapHashToEntry.assign( key.view(), key.getHash(), Entry{ wireName, category } );
        if ( assigned.has_value() == false && inoutClash.empty() )
            inoutClash = string( assigned.error().detail() );
    }

    void TypeRegistry::WireNameTable::remove( const hashed_string& name, const Category category )
    {
        const Entry* const pExisting = _mapHashToEntry.find( name.getHash() );
        if ( pExisting != nullptr && pExisting->_category == category )
            (void)_mapHashToEntry.erase( name.view(), name.getHash() ); // 해시만 같은 남의 이름이면 지우지 않는다
    }

    hashed_string TypeRegistry::WireNameTable::findName( const uint32 nameHash ) const
    {
        const Entry* const pEntry = _mapHashToEntry.find( nameHash );
        return pEntry != nullptr ? pEntry->_name : hashed_string{};
    }

    void TypeRegistry::registerRetiredTypeName( const utf8* pRetiredName )
    {
        if ( StringUtil::isNullOrEmpty( pRetiredName ) )
            return;
        const hashed_string    retiredName{ pRetiredName };
        string                 wireNameClash;
        unique_lock<spin_lock> lock{ _mutex };
        // 지운 이름은 모듈을 내려도 빼지 않는다(`WireNameTable::remove` 는 종류가 다른 항목을 두므로 늘 남는다).
        _wireNameTable.assign( retiredName, hashed_string{}, WireNameTable::Category::Retired, wireNameClash );
        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
    }

    void TypeRegistry::registerEnumInfo( EnumInfo&& info )
    {
        if ( info._moduleName.empty() )
            FatalFormat::reportFatalError( "Reflected enum %# has no module name - its registration was not generated by ReflectionParser --module", info._fullyQualifiedName.c_str() );
        // 열거자 해시 충돌은 이 열거형 하나만 보므로 잠금 앞에서 찾는다(잠금 안에서 열거자를 모두 걸으면 다른 스레드의 찾기가 그만큼 기다린다).
        hashed_string       clashFirst;
        hashed_string       clashSecond;
        int64               clashFirstValue{ 0 };
        int64               clashSecondValue{ 0 };
        const bool          bNameClash = TypeRegistryInternal::tryGetNameHashClash( info, clashFirst, clashFirstValue, clashSecond, clashSecondValue );
        const hashed_string enumName   = info._fullyQualifiedName;
        const hashed_string shortName  = info._name;

        string        wireNameClash;
        hashed_string shadowedFullyQualifiedName;

        unique_lock<spin_lock> lock{ _mutex };
        _editorMetadataTable.attach( info );
        EnumInfo& registered = _registeredEnumTable.insert( std::move( info ) );
        _wireNameTable.assign( enumName, enumName, WireNameTable::Category::Enum, wireNameClash );
        if ( shortName.empty() == false && shortName != enumName )
        {
            // 타입과 같은 규칙이다. 짧은 이름이 다른 enum 을 가리키고 있으면 먼저 것을 둔다(에셋의 enum 필드는 짧은 이름으로 찾기도 한다).
            shadowedFullyQualifiedName = _registeredEnumTable.linkName( shortName, registered );
            if ( shadowedFullyQualifiedName.empty() )
                _wireNameTable.assign( shortName, enumName, WireNameTable::Category::Enum, wireNameClash );
        }
        // 이름의 답이 없음에서 이 열거형으로 바뀔 수 있다. 미등록을 기록해 둔 열거형 캐시(`EnumNameCache`)가 다시 찾게 한다.
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );

        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );
        if ( shadowedFullyQualifiedName.empty() == false )
        {
            SW_LOG_ERROR_ID( "Reflection.EnumShortNameCollision", "Reflected enum name '%#' already means %# - %# is reachable only by its full name; short names must be unique",
                             shortName.c_str(), shadowedFullyQualifiedName.c_str(), enumName.c_str() );
        }
        if ( bNameClash )
        {
            SW_LOG_ERROR_ID( "Reflection.EnumeratorHashClash", "Enum %# has enumerators '%#' (%#) and '%#' (%#) with the same name hash but different values - binary saves and "
                                                               "case-insensitive text cannot tell them apart; rename one",
                             enumName.c_str(), clashFirst.c_str(), clashFirstValue, clashSecond.c_str(), clashSecondValue );
        }
    }

    void TypeRegistry::EditorMetadataTable::attach( TypeInfo& info )
    {
        const TypeEditorMetadataSource* pSource = TypeEditorMetadataRegistry::find( info._fullyQualifiedName.view() );
        if ( pSource == nullptr )
            return;
        unique_ptr<TypeEditorMetadataSet> pSet = make_unique<TypeEditorMetadataSet>();
        pSource->fill( *pSet );
        info._metadata.edit()._pEditor = &pSet->_type;
        TypeRegistryInternal::linkEditorMetadata( info._listProperty, pSet->_mapProperty, []( const PropertyInfo& prop )
        { return prop._name; } );
        TypeRegistryInternal::linkEditorMetadata( info._listEvent, pSet->_mapEvent, []( const EventInfo& event )
        { return event._name; } );
        TypeRegistryInternal::linkEditorMetadata( info._listMethod, pSet->_mapFunction, []( const FunctionInfo& method )
        { return method._hashName; } );
        TypeRegistryInternal::replaceRetiring( _mapType[info._fullyQualifiedName], std::move( pSet ), _listRetiredType );
    }

    void TypeRegistry::EditorMetadataTable::attach( EnumInfo& info )
    {
        const EnumEditorMetadataSource* pSource = EnumEditorMetadataRegistry::find( info._fullyQualifiedName.view() );
        if ( pSource == nullptr )
            return;
        unique_ptr<EnumEditorMetadata> pMetadata = make_unique<EnumEditorMetadata>();
        pSource->fill( *pMetadata );
        info._pEditor = pMetadata.get();
        TypeRegistryInternal::replaceRetiring( _mapEnum[info._fullyQualifiedName], std::move( pMetadata ), _listRetiredEnum );
    }

    void TypeRegistry::registerPendingTypes( TypeAutoRegister* pClassHead, EnumAutoRegister* pEnumHead )
    {
        // 프로파일 구간은 부르는 쪽(`engine::ModuleRegistrationUtil::registerModuleTypes` 의 `Reflection.registerModuleTypes`)이 연다. 프로파일러는 Engine 이라 반사 몸통이 열지 못한다.
        // 감시 값: 배치 하나의 등록 시간과 수(서술자 표에서 리플렉션 정보를 짓는 몫).
        Stopwatch batchTimer;
        uint32    classCount = 0;
        uint32    enumCount  = 0;
        {
            unique_lock<spin_lock> lock{ _mutex };
            _inheritanceCacheBuilder.beginBatch();
        }
        TypeAutoRegister* pCurrentClass = pClassHead;
        while ( pCurrentClass != nullptr )
        {
            registerType( pCurrentClass->_pGetDesc() );
            ++classCount;
            pCurrentClass = pCurrentClass->_pNext;
        }

        EnumAutoRegister* pCurrentEnum = pEnumHead;
        while ( pCurrentEnum != nullptr )
        {
            registerEnum( pCurrentEnum->_pGetDesc() );
            ++enumCount;
            pCurrentEnum = pCurrentEnum->_pNext;
        }

        // 이 배치의 마지막 삽입까지 끝난 지금, 바뀐 타입과 그 자손의 캐시를 한 번에 다시 짓는다. 여기는 아직 단일 스레드다.
        vector<TypeInfo*> listRebuilt;
        {
            unique_lock<spin_lock> lock{ _mutex };
            _inheritanceCacheBuilder.endBatch( _registeredTypeTable, listRebuilt );
        }
        reportInheritanceProblems( listRebuilt );
        if ( classCount + enumCount > 0 )
        {
            SW_LOG_INFO_ID( "Reflection.RegisterBatchTime", "Registered %# type(s) and %# enum(s) in %# ms (relinked %#).", classCount, enumCount,
                            batchTimer.getElapsed().toSeconds() * constant::time::kMillisecondsPerSecond, static_cast<uint32>( listRebuilt.size() ) );
        }
    }

    TypeInfo* TypeRegistry::RegisteredTypeTable::find( const hashed_string& nameOrFullyQualifiedName, const bool bIncludeDead ) const
    {
        const auto      directIt = _mapType.find( nameOrFullyQualifiedName );
        TypeInfo* const pDirect  = directIt != _mapType.end() ? directIt->second.get() : nullptr;
        if ( pDirect != nullptr && pDirect->isAlive() )
            return pDirect;
        // 묘비의 정규 이름을 뒤를 이은 타입이 별칭으로 받았을 수 있다(핫 리로드로 형식 이름을 바꾸고 `REFLECT( Alias = 옛 이름 )` 을 적은 경우) — 묘비에서 멈추면 옛 이름이 풀리지 않는다.
        const auto      aliasIt = _mapAlias.find( nameOrFullyQualifiedName );
        const auto      typeIt  = aliasIt != _mapAlias.end() ? _mapType.find( aliasIt->second ) : _mapType.end();
        TypeInfo* const pNamed  = typeIt != _mapType.end() ? typeIt->second.get() : nullptr;
        if ( pNamed != nullptr && pNamed->isAlive() )
            return pNamed;
        if ( bIncludeDead == false )
            return nullptr;
        return pDirect != nullptr ? pDirect : pNamed;
    }

    const TypeInfo* TypeRegistry::RegisteredTypeTable::findAlive( const void* pContext, const hashed_string& name )
    {
        const TypeInfo* const pType = static_cast<const RegisteredTypeTable*>( pContext )->find( name, false );
        return pType != nullptr && pType->hasFlag( TypeDescFlag::DevReflect ) == false ? pType : nullptr;
    }

    const hashed_string& TypeRegistry::RegisteredTypeTable::getKey( const TypeInfo& info )
    {
        return info._fullyQualifiedName.empty() ? info._name : info._fullyQualifiedName;
    }

    TypeInfo& TypeRegistry::RegisteredTypeTable::insert( TypeInfo&& info, const TypeInfo*& pOutRetired )
    {
        // 같은 정규 이름이 있으면(핫 리로드 · 묘비) 새 객체로 판을 바꾼다. 옛 객체를 제자리에서 덮으면(`operator=`) 잠금 없이 든 포인터로 목록을 읽던
        // 스레드가 반쯤 옮겨진 벡터를 본다. 옛 객체는 죽은 채(`isAlive` false) 내용 그대로 레지스트리가 사는 동안 남는다 — 든 포인터의 읽기는 온전한
        // 옛 내용을 끝까지 보고, 낡음은 살아 있음 · 내용 세대(`PropertyHandle`)로 안다. 이름 조회 · 세대를 담은 캐시(`TypeLookupCache`)는 세대가 올라
        // 새 객체를 찾고, 자손의 부모 링크는 이 타입과 자손을 다시 이을 때 새 객체로 바뀐다(배치 안이면 배치 끝이).
        // 언리얼 핫 리로드도 새 `UClass` 를 만들고 옛 것(REINST_)을 남겨 둔다.
        unique_ptr<TypeInfo>& pSlot = _mapType[getKey( info )];
        pOutRetired                 = pSlot.get();
        info._typeID                = pOutRetired != nullptr ? pOutRetired->_typeID : s_typeIDCounter.fetch_add( 1, std::memory_order_relaxed ) + 1;
        if ( pSlot != nullptr )
            pSlot->_castHeader._bAlive.store( SW_FALSE, std::memory_order_release );
        TypeRegistryInternal::replaceRetiring( pSlot, make_unique<TypeInfo>( std::move( info ) ), _listRetired ); // 생성 코드는 옮겨 넘긴다. 프로퍼티 목록을 다시 복사하지 않는다
        return *pSlot;
    }

    hashed_string TypeRegistry::RegisteredTypeTable::linkAlias( const hashed_string& alias, const TypeInfo& target )
    {
        const hashed_string& key     = getKey( target );
        const auto [iter, bInserted] = _mapAlias.emplace( alias, key );
        if ( bInserted || iter->second == key )
            return {};
        // 내려간 타입(묘비)의 이름은 이어받는다.
        const auto previousIt = _mapType.find( iter->second );
        if ( previousIt != _mapType.end() && previousIt->second->isAlive() )
            return iter->second;
        iter->second = key;
        return {};
    }

    void TypeRegistry::RegisteredTypeTable::collectAlive( vector<const TypeInfo*>& outListType ) const
    {
        for ( [[maybe_unused]] const auto& [fullyQualifiedName, pInfo] : _mapType )
        {
            if ( pInfo->isAlive() && pInfo->hasFlag( TypeDescFlag::DevReflect ) == false )
                outListType.push_back( pInfo.get() );
        }
    }

    void TypeRegistry::RegisteredTypeTable::collectModule( const hashed_string& moduleName, TypeInvalidationRoots& outRoots ) const
    {
        for ( [[maybe_unused]] const auto& [fullyQualifiedName, pInfo] : _mapType )
        {
            if ( pInfo->_moduleName == moduleName && pInfo->isAlive() )
                outRoots._uniqueType.insert( pInfo.get() );
        }
    }

    void TypeRegistry::RegisteredTypeTable::collectAffected( const TypeInvalidationRoots& roots, vector<TypeInfo*>& outListType ) const
    {
        const unordered_set<const TypeInfo*>& uniqueRoot = roots._uniqueType;
        if ( uniqueRoot.empty() )
            return;
        for ( [[maybe_unused]] const auto& [fullyQualifiedName, pInfo] : _mapType )
        {
            if ( pInfo->isAlive() == false )
                continue;
            // 부모 이름을 따라 올라가며 바뀐 타입을 만나는지 본다. 묘비도 따라간다(해제가 내려가는 타입의 자손을 찾는다). 순환은 깊이 상한에서 끊긴다.
            const TypeInfo* pCurrent  = pInfo.get();
            bool            bAffected = ContainerUtil::contains( uniqueRoot, pCurrent );
            for ( uint32 depth = 0; bAffected == false && depth < constant::reflection::kParentChainLimits._maxDepth && pCurrent->_parentFullyQualifiedName.empty() == false; ++depth )
            {
                pCurrent = find( pCurrent->_parentFullyQualifiedName, true );
                if ( pCurrent == nullptr )
                    break;
                bAffected = ContainerUtil::contains( uniqueRoot, pCurrent );
            }
            if ( bAffected )
                outListType.push_back( pInfo.get() );
        }
    }

    void TypeRegistry::RegisteredTypeTable::retireModule( const hashed_string& moduleName, const TypeInvalidationRoots& unloading, WireNameTable& wireNameTable )
    {
        // 지우지 않고 묘비를 남긴다. 밖에서 가진 포인터(`TypeLookupCache` 의 정적 슬롯, 다른 모듈 타입의 부모 포인터)가
        // 허공을 가리키지 않도록 객체는 그 자리에 둔다. `findType` 은 해제된 타입을 nullptr 로 답하고, 같은 정규 이름이
        // 다시 로드되면 새 객체가 서고 묘비는 물러난 판으로 남는다(`insert`).
        // 해시 표는 내려가는 이름만 뺀다. 남은 이름 전체로 다시 지으면 모듈 하나 내리기가 모든 타입 수에 비례하고, 종료는 모듈 수만큼 그것을 되풀이했다.
        // 다시 지을 때만 들던 경우는 충돌로 거절된 이름이 비는 해시를 얻는 것뿐인데, 그 거절은 등록에서 이미 오류다(`Reflection.TypeNameHashClash`).
        for ( auto& [fullyQualifiedName, pInfo] : _mapType )
        {
            // 살아서 내려가는 판만 본다. 이미 묘비였던 판은 앞선 내리기가 이름을 빼고 비웠다.
            if ( ContainerUtil::contains( unloading._uniqueType, pInfo.get() ) == false )
                continue;
            wireNameTable.remove( fullyQualifiedName, WireNameTable::Category::Class );
            // 내용은 지금 비운다. 모듈 코드를 가리키는 델리게이트를 모듈이 언로드된 뒤에 파괴하면 안 된다.
            pInfo->clearContent();
            pInfo->_castHeader._bAlive.store( SW_FALSE, std::memory_order_release );
        }
        // 다시 등록되어 물러난 옛 판도 같은 까닭으로 지금 비운다(객체는 레지스트리가 사는 동안 남는다). 이미 비운 판(묘비였던 판)은 건너뛴다.
        for ( const unique_ptr<TypeInfo>& pRetired : _listRetired )
        {
            const bool bHoldsContent = pRetired->_destroyInstance != nullptr || pRetired->_listProperty.empty() == false || pRetired->_listMethod.empty() == false ||
                                       pRetired->_listEvent.empty() == false;
            if ( pRetired->_moduleName == moduleName && bHoldsContent )
                pRetired->clearContent();
        }

        // 사라진 타입을 가리키던 별칭도 같이 정리한다. 남겨 두면 조회가 빈 항목을 따라가 nullptr 를 반환한다.
        for ( auto it = _mapAlias.begin(); it != _mapAlias.end(); )
        {
            const auto typeIt = _mapType.find( it->second );
            if ( typeIt == _mapType.end() || typeIt->second->isAlive() == false )
            {
                wireNameTable.remove( it->first, WireNameTable::Category::Class );
                it = _mapAlias.erase( it );
            }
            else
            {
                ++it;
            }
        }
    }

    EnumInfo* TypeRegistry::RegisteredEnumTable::find( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const auto it = _mapName.find( nameOrFullyQualifiedName );
        return it != _mapName.end() ? it->second : nullptr;
    }

    EnumInfo& TypeRegistry::RegisteredEnumTable::insert( EnumInfo&& info )
    {
        // 같은 정규 이름이면 새 객체로 판을 바꾼다(`RegisteredTypeTable::insert` 와 같은 규칙) — 옛 객체에 덮어쓰면 잠금 없이 든 포인터로 이름 표를 읽던 스레드가 옮겨지는 맵을 본다.
        // 옛 판은 내용 그대로 레지스트리가 사는 동안 남고, 그 판을 가리키던 이름 · 별칭은 새 판으로 옮긴다(세대를 담은 캐시 `EnumNameCache` 는 세대가 올라 다시 찾는다).
        unique_ptr<EnumInfo>& pSlot    = _mapEnum[info._fullyQualifiedName];
        const EnumInfo* const pRetired = pSlot.get();
        TypeRegistryInternal::replaceRetiring( pSlot, make_unique<EnumInfo>( std::move( info ) ), _listRetired );
        EnumInfo& registered = *pSlot;
        if ( pRetired != nullptr )
        {
            for ( auto& [name, pNamed] : _mapName )
            {
                if ( pNamed == pRetired )
                    pNamed = &registered;
            }
        }
        _mapName.insert_or_assign( registered._fullyQualifiedName, &registered );
        return registered;
    }

    hashed_string TypeRegistry::RegisteredEnumTable::linkName( const hashed_string& name, EnumInfo& target )
    {
        // 내리는 모듈의 이름은 이 표에서 지우므로(`retireModule`) 남은 항목은 살아 있다. 정규 이름 하나에 객체 하나라 주소가 같으면 같은 열거형이다.
        const auto [iter, bInserted] = _mapName.emplace( name, &target );
        return bInserted || iter->second == &target ? hashed_string{} : iter->second->_fullyQualifiedName;
    }

    void TypeRegistry::RegisteredEnumTable::collect( vector<const EnumInfo*>& outListEnum ) const
    {
        outListEnum.reserve( _mapEnum.size() );
        for ( const auto& [name, pEnumInfo] : _mapName )
        {
            if ( name == pEnumInfo->_fullyQualifiedName )
                outListEnum.push_back( pEnumInfo );
        }
    }

    void TypeRegistry::RegisteredEnumTable::retireModule( const hashed_string& moduleName, WireNameTable& wireNameTable )
    {
        // 이름만 정리한다. 객체는 `_mapEnum` 에 남는다(묘비). 반환한 포인터가 허공을 가리키지 않고, 다시 로드되면 새 객체가 서고 묘비는 물러난 판으로 남는다.
        // 묘비의 이름 목록(`_listDenseName`, `_mapValueToName`)은 `EnumInfo` 가 가진 intern 된 이름이라 모듈 해제와 무관하게 그대로 둔다. 열거자 값 표는 모듈의 상수라 비운다.
        for ( auto it = _mapName.begin(); it != _mapName.end(); )
        {
            if ( it->second->_moduleName == moduleName )
            {
                it->second->_pData = nullptr;
                wireNameTable.remove( it->first, WireNameTable::Category::Enum );
                it = _mapName.erase( it );
            }
            else
            {
                ++it;
            }
        }
    }

    TypeRegistry::InheritanceCacheBuilder::InheritanceCacheBuilder()
        : _pBatchRoot{ make_unique<TypeInvalidationRoots>() }
    {
    }

    void TypeRegistry::InheritanceCacheBuilder::endBatch( const RegisteredTypeTable& registeredTypeTable, vector<TypeInfo*>& outListRebuilt )
    {
        --_batchDepth;
        if ( _batchDepth != 0 )
            return;
        registeredTypeTable.collectAffected( *_pBatchRoot, outListRebuilt );
        rebuild( outListRebuilt, registeredTypeTable );
        _pBatchRoot->_uniqueType.clear();
    }

    void TypeRegistry::InheritanceCacheBuilder::markChanged( const TypeInfo& changed, const RegisteredTypeTable& registeredTypeTable, vector<TypeInfo*>& outListRebuilt )
    {
        if ( _batchDepth != 0 )
        {
            _pBatchRoot->_uniqueType.insert( &changed );
            return;
        }
        registeredTypeTable.collectAffected( TypeInvalidationRoots{ { &changed } }, outListRebuilt );
        rebuild( outListRebuilt, registeredTypeTable );
    }

    void TypeRegistry::InheritanceCacheBuilder::removeRetired( const TypeInfo* pRetired )
    {
        if ( pRetired != nullptr )
            _pBatchRoot->_uniqueType.erase( pRetired );
    }

    void TypeRegistry::InheritanceCacheBuilder::rebuild( const vector<TypeInfo*>& listType, const RegisteredTypeTable& registeredTypeTable )
    {
        // 부모 링크와 조상 표는 이 독점 잠금 안에서 새 값으로 바로 바꾼다 — 비웠다가 잠금 밖에서 다시 찾던 틈에 읽기가 끊긴 사슬을 보거나,
        // 읽기가 표를 함께 지어 낡은 사슬로 덮을 수 있었다. 쓰는 쪽이 잠금으로 하나뿐이고 읽기(캐스트)는 원자값만 본다.
        // 언리얼(`UStruct::ReinitializeBaseChainArray` 는 링크 때 쓰기 쪽이 짓고 `IsChildOf` 는 읽기만) · Godot(`ClassDB` 쓰기 잠금 안에서 상속 기록)과 같은 자리다.
        for ( TypeInfo* pType : listType )
        {
            const TypeInfo* pParent = pType->_parentFullyQualifiedName.empty() ? nullptr : registeredTypeTable.find( pType->_parentFullyQualifiedName, false );
            pType->linkParentType( pParent );
        }
        // 표는 부모 링크가 모두 바뀐 뒤에 짓는다. 표는 사슬 끝까지 따라가고, 사슬 걷기(`TypeInfo::getTypeChain`)는 레지스트리 타입에서 잠그지 않는다.
        for ( const TypeInfo* pType : listType )
        {
            pType->clearAncestorDisplay();
            (void)pType->computeAncestorDisplay();
        }
        // 상속 목록도 이 잠금 안에서 새 판으로 바꿔 끼운다(`TypeInfo::InheritedPropertySlot`) — 해제하는 모듈의 프로퍼티를 가리키던 옛 판은 모듈이 살아 있는 지금 물러난다.
        // 예전에는 여기서 비우고 잠금 밖에서 같은 벡터를 다시 채워, 그 틈에 다른 스레드의 조회가 "짓지 않았다" 로 멈추거나 반쯤 찬 목록을 읽었다(모듈 로드가
        // 단일 스레드라는 가정에 기댔다). 짓기는 레지스트리를 다시 잠그지 않는다 — 사슬 걷기는 위에서 바꾼 링크만 읽는다.
        for ( TypeInfo* pType : listType )
        {
            pType->rebuildDerivedCaches();
        }
        // 판정(세이브 옵트인, 검증 함수 유무, POD)도 이 잠금 안에서 모든 상속 목록을 지은 뒤 구한다 — 검증 판정이 칸 타입의 목록을 재귀로 읽는다.
        // 예전에는 잠금 밖에서 구해 새로 올라온 타입이 판정 없이 보이는 틈이 있었고, 두 쓰기가 같은 타입의 판정 비트를 겹쳐 썼다. 칸 타입은 잠그지 않는 조회로 찾는다.
        const TypeResolver resolver{ &registeredTypeTable, &RegisteredTypeTable::findAlive };
        for ( TypeInfo* pType : listType )
        {
            pType->computeDerivedFlags( resolver );
        }
        _rebuiltCount += listType.size();
    }

    void TypeRegistry::reportInheritanceProblems( const vector<TypeInfo*>& listType ) const
    {
        for ( const TypeInfo* pType : listType )
        {
            if ( pType->_parentFullyQualifiedName.empty() == false && pType->getTypeChain().isLoop() )
                SW_LOG_ERROR_ID( "Reflection.ParentChainLoop", "Reflection parent chain loops at '%#' - returning own properties only.", pType->_fullyQualifiedName.c_str() );
        }
        TypeRegistryInternal::reportHiddenBaseProperties( listType );
        TypeRegistryInternal::reportFieldNameHashClashes( listType );
        TypeRegistryInternal::reportInterfaceProblems( listType );
    }

    string TypeRegistry::describeType( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const TypeInfo* pType = findType( nameOrFullyQualifiedName );
        if ( pType == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "TYPE '%#' is not registered (no REFLECT, its module is not loaded, or a typo)\n", nameOrFullyQualifiedName.c_str() );
            return missing.toString();
        }

        // 부모 사슬은 기반부터 찍는다. 사슬이 고리 · 상한이 아닌데 끝 타입에 부모 이름이 남았으면 찾을 수 없는 부모다(부모가 늦게 등록된 경우가 여기서 보인다).
        const TypeInfo::Chain listChain        = pType->getTypeChain();
        const TypeInfo&       chainEnd         = *listChain[listChain.size() - 1];
        const bool            bChainCut        = listChain.isLoop() || listChain._bCapped != SW_FALSE;
        const hashed_string   unresolvedParent = bChainCut ? hashed_string{} : chainEnd._parentFullyQualifiedName;

        StringBuilder<constant::buffer::kMax8192> out;
        out.appendFormat( "TYPE %# (module %#, %# bytes%#)\n", pType->_fullyQualifiedName.c_str(),
                          pType->_moduleName.empty() ? "?" : pType->_moduleName.c_str(), static_cast<uint64>( pType->_size ),
                          pType->isAlive() ? "" : ", module unloaded" );
        if ( listChain.size() > 1 )
        {
            out.append( "  parents: " );
            const span<const TypeInfo* const> listParent( listChain.begin() + 1, listChain.size() - 1 ); // 첫 칸은 자기 자신이다
            StringUtil::appendJoined( out, listParent, " -> ", []( const TypeInfo* pParent )
            { return pParent->_fullyQualifiedName.c_str(); } );
            out.append( "\n" );
        }
        if ( unresolvedParent.empty() == false )
        {
            out.appendFormat( "  parent '%#' is not registered (not reflected, or its module is not loaded) - nothing it declares is listed\n",
                              unresolvedParent.c_str() );
        }

        for ( uint32 chainIndex = listChain.size(); chainIndex-- > 0; )
        {
            const TypeInfo& level = *listChain[chainIndex];
            out.appendFormat( "  [%#]\n", level._fullyQualifiedName.c_str() );
            for ( const PropertyInfo& prop : level._listProperty )
            {
                out.appendFormat( "    PROPERTY %# : %#", prop._name.c_str(), prop._typeName.c_str() );
                if ( prop._bIsBitField == SW_TRUE )
                    out.appendFormat( "  @byte %# mask 0x%x (bit field)", static_cast<uint64>( prop.getOffset() ), static_cast<uint32>( prop.getBitMask() ) );
                else if ( prop._pValueAccessor != nullptr )
                    out.append( "  @accessor" );
                else
                    out.appendFormat( "  @offset %#", static_cast<uint64>( prop.getOffset() ) );
                if ( prop._bIsContainer == SW_TRUE )
                {
                    out.appendFormat( "  [%# element=%#%#%#]", ReflectionNameUtil::toString( prop._container._category ), prop._container._elementTypeName.c_str(),
                                      prop._container._keyTypeName.empty() ? "" : " key=", prop._container._keyTypeName.c_str() );
                }
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::HasMinRange ) )
                    out.appendFormat( "  Min=%#", prop._metadata->_minRange );
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::HasMaxRange ) )
                    out.appendFormat( "  Max=%#", prop._metadata->_maxRange );
                if ( prop._metadata->_maxCount != 0 )
                    out.appendFormat( "  MaxCount=%#", prop._metadata->_maxCount );
                // 경계 비트는 위에서 값으로 적었다
                uint32 remaining = static_cast<uint32>(
                    EnumUtil::clearFlag( prop._metadata->_flags, EnumUtil::setFlag( PropertyMetadataFlag::HasMinRange, PropertyMetadataFlag::HasMaxRange ) ) );
                for ( uint32 flag = 1u; remaining != 0; flag <<= 1 )
                {
                    if ( ( remaining & flag ) == 0 )
                        continue;
                    remaining &= ~flag;
                    out.appendFormat( "  [%#]", EnumNameCache::getEnumName( static_cast<PropertyMetadataFlag>( flag ) ) );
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
                TypeRegistryInternal::appendParameterList( out, method._listParameter );
                out.appendFormat( ") -> %#\n", method._returnTypeName.empty() ? "void" : method._returnTypeName.c_str() );
            }
            for ( const EventInfo& event : level._listEvent )
            {
                out.appendFormat( "    EVENT %#(", event._name.c_str() );
                TypeRegistryInternal::appendParameterList( out, event._listParameter );
                out.append( ")\n" );
            }
        }
        return out.toString();
    }

    string TypeRegistry::describeEnum( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const EnumInfo* pEnum = findEnum( nameOrFullyQualifiedName );
        if ( pEnum == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> missing;
            missing.appendFormat( "ENUM '%#' is not registered (no ENUM(), its module is not loaded, or a typo)\n", nameOrFullyQualifiedName.c_str() );
            return missing.toString();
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
        return out.toString();
    }

    void TypeRegistry::unregisterTypesByModule( string_view moduleName )
    {
        unique_lock<spin_lock> lock{ _mutex };
        hashed_string          hashModule( moduleName.data(), static_cast<uint32>( moduleName.size() ) );

        // 내려가는 타입의 자손(다른 모듈)을 묘비로 바꾸기 전에 찾는다 — 그 자손만 상속 캐시(내려가는 모듈의 접근자를 가리킨다)를 버리고 다시 짓는다.
        TypeInvalidationRoots unloading;
        _registeredTypeTable.collectModule( hashModule, unloading );
        vector<TypeInfo*> listRebuilt;
        _registeredTypeTable.collectAffected( unloading, listRebuilt );
        (void)VectorUtil::removeIf( listRebuilt, [&unloading]( const TypeInfo* pType )
        { return ContainerUtil::contains( unloading._uniqueType, pType ); } );

        _registeredTypeTable.retireModule( hashModule, unloading, _wireNameTable );
        _registeredEnumTable.retireModule( hashModule, _wireNameTable );

        // 자손의 부모 포인터는 해제된 부모를 가리킨다. 이름으로 다시 찾아 바꾼다(해제된 타입은 찾지 못해 사슬은 거기서 끝난다).
        // 상속 목록은 내려가는 모듈의 프로퍼티를 가리킨다 — 모듈이 아직 살아 있는 지금 버린다(`clearContent` 와 같은 이유).
        _inheritanceCacheBuilder.rebuild( listRebuilt, _registeredTypeTable );
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
        lock.unlock();
        reportInheritanceProblems( listRebuilt );
    }

    void TypeRegistry::registerTypeAlias( const utf8* pAliasName, const utf8* pCanonicalName )
    {
        if ( pAliasName == nullptr || pCanonicalName == nullptr )
            return;
        if ( StringUtil::equals( pAliasName, pCanonicalName ) )
            return;

        const hashed_string aliasName{ pAliasName };
        string              wireNameClash;
        vector<TypeInfo*>   listRebuilt;

        unique_lock<spin_lock> lock{ _mutex };
        const TypeInfo* const  pTarget = _registeredTypeTable.find( hashed_string{ pCanonicalName }, false ); // pCanonicalName 도 짧은 이름(별칭)일 수 있다
        if ( pTarget == nullptr )
            return;

        // 별칭이 이미 다른 살아 있는 타입을 가리키면 덮지 않는다 — 예전에는 조용히 덮어, 그 옛 이름으로 저장된 씬 · 세이브가 다른 타입으로 풀렸다.
        // 같은 타입으로 다시 거는 것(핫 리로드)과 내려간 타입(묘비)의 이름을 이어받는 것은 그대로 받는다.
        const hashed_string previousFullyQualifiedName = _registeredTypeTable.linkAlias( aliasName, *pTarget );
        if ( previousFullyQualifiedName.empty() == false )
        {
            lock.unlock();
            SW_LOG_ERROR_ID( "Reflection.TypeAliasConflict", "Type alias '%#' already names the live type '%#' - refused to point it at '%#'; rename one of the aliases",
                             pAliasName, previousFullyQualifiedName.c_str(), pCanonicalName );
            return;
        }
        _wireNameTable.assign( aliasName, pTarget->getCanonicalName(), WireNameTable::Category::Class, wireNameClash );
        // 별칭이 생기면 같은 이름의 답이 nullptr 에서 타입으로 바뀔 수 있다.
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
        // 옛 이름을 부모로 적은 타입이 이제 이 타입에 이어진다 — 그 자손을 다시 짓는다(배치 안이면 배치 끝이).
        _inheritanceCacheBuilder.markChanged( *pTarget, _registeredTypeTable, listRebuilt );
        lock.unlock();
        reportInheritanceProblems( listRebuilt );
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );

        // 네임스페이스까지 적은 꼴도 같은 길로 건다. 예전에는 이 꼴만 충돌을 보지 않고 덮었다.
        const string qualified = TypeRegistryInternal::qualifyAliasWithNamespace( pAliasName, pCanonicalName );
        if ( qualified.empty() == false )
            registerTypeAlias( qualified.c_str(), pCanonicalName );
    }

    void TypeRegistry::registerEnumAlias( const utf8* pAliasName, const utf8* pCanonicalName )
    {
        if ( pAliasName == nullptr || pCanonicalName == nullptr )
            return;
        if ( StringUtil::equals( pAliasName, pCanonicalName ) )
            return;

        const hashed_string aliasName{ pAliasName };
        string              wireNameClash;

        unique_lock<spin_lock> lock{ _mutex };
        EnumInfo* const        pTarget = _registeredEnumTable.find( hashed_string{ pCanonicalName } );
        if ( pTarget == nullptr )
            return;

        // 타입 별칭과 같은 규칙: 이 이름이 이미 다른 열거형을 가리키면 덮지 않는다. 덮으면 그 옛 이름으로 저장된 값이 다른 열거형으로 풀린다.
        const hashed_string previousFullyQualifiedName = _registeredEnumTable.linkName( aliasName, *pTarget );
        if ( previousFullyQualifiedName.empty() == false )
        {
            lock.unlock();
            SW_LOG_ERROR_ID( "Reflection.EnumAliasConflict", "Enum alias '%#' already names the enum '%#' - refused to point it at '%#'; rename one of the aliases",
                             pAliasName, previousFullyQualifiedName.c_str(), pCanonicalName );
            return;
        }
        _wireNameTable.assign( aliasName, pTarget->_fullyQualifiedName, WireNameTable::Category::Enum, wireNameClash );
        // 별칭이 생기면 같은 이름의 답이 nullptr 에서 열거형으로 바뀔 수 있다(타입 별칭과 같은 규칙).
        s_typeTableGeneration.fetch_add( 1, std::memory_order_acq_rel );
        lock.unlock();
        TypeRegistryInternal::reportWireTypeNameClash( wireNameClash );

        const string qualified = TypeRegistryInternal::qualifyAliasWithNamespace( pAliasName, pCanonicalName );
        if ( qualified.empty() == false )
            registerEnumAlias( qualified.c_str(), pCanonicalName );
    }

    const TypeInfo* TypeRegistry::findType( const hashed_string& nameOrFullyQualifiedName ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        // 해제된 타입(모듈 해제, 묘비)은 없는 것으로 답한다. 객체는 남아 있어도 이름 조회는 살아 있는 것만 반환한다.
        return RegisteredTypeTable::findAlive( &_registeredTypeTable, nameOrFullyQualifiedName );
    }

    const atomic<uint32>& TypeTableGeneration::getCounter()
    {
        return s_typeTableGeneration;
    }

    const TypeInfo* TypeLookupCache::findSlow( const utf8* pFullyQualifiedName ) const
    {
        return findSlow( hashed_string{ pFullyQualifiedName } );
    }

    const TypeInfo* TypeLookupCache::findDevReflect( const utf8* pFullyQualifiedName )
    {
        return TypeRegistry::findBoundDevReflectType( hashed_string{ pFullyQualifiedName } );
    }

    const TypeInfo* TypeLookupCache::findSlow( const hashed_string& fullyQualifiedName ) const
    {
        // 세대는 찾기 전에 읽는다. 찾는 사이 등록이 끼면 옛 세대가 남아 다음 호출이 다시 찾는다(그 반대는 없다).
        const uint32    generation = s_typeTableGeneration.load( std::memory_order_acquire );
        const TypeInfo* pType      = nullptr;
        if ( TypeRegistry::tryFindBoundType( fullyQualifiedName, pType ) == false )
            return nullptr; // 레지스트리가 아직 없으면 칸을 건드리지 않는다(다음 호출이 다시 본다)
        // 해제된 타입(묘비)은 `findType` 이 "없음" 으로 답해 그대로 적는다 — 적중 경로(`tryGetCached`)가 `isAlive` 를 보지 않는다. 되살림은 세대를 올려 다시 찾게 한다.
        _slot.set( generation, pType );
        _pGenerationCounter.store( &s_typeTableGeneration, std::memory_order_release );
        return pType;
    }

    const EnumInfo* TypeRegistry::findEnum( const hashed_string& nameOrFullyQualifiedName ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _registeredEnumTable.find( nameOrFullyQualifiedName );
    }

    const EnumInfo* TypeRegistry::findEnumByTypeFullyQualifiedName( const hashed_string& fullyQualifiedName ) const
    {
        const EnumInfo* pInfo = findEnum( fullyQualifiedName );
        if ( pInfo != nullptr )
            return pInfo;
        const utf8* pCstr = fullyQualifiedName.c_str();
        if ( pCstr == nullptr || *pCstr == 0 )
            return nullptr;
        const string_view fullyQualifiedNameView{ pCstr };
        const string_view leaf = ReflectionNameUtil::getScopeLeaf( fullyQualifiedNameView );
        if ( leaf.size() == fullyQualifiedNameView.size() )
            return nullptr; // 범위가 없다. 위에서 이미 그 이름으로 찾았다
        const EnumInfo* pLeafInfo = findEnum( hashed_string( leaf.data(), static_cast<uint32>( leaf.size() ) ) );
        if ( pLeafInfo == nullptr )
            return nullptr;
        // 짧은 이름은 먼저 등록한 열거형 하나를 가리킨다. 앞 범위만 덜 적은 이름이면 받고, 다른 이름공간의 같은 이름이면 그 열거형의 값 · 크기로 읽지 않게 버린다.
        const string_view foundFullyQualifiedName = pLeafInfo->_fullyQualifiedName.view();
        const bool        bSameEnum               = TypeRegistryInternal::isScopeSuffix( foundFullyQualifiedName, fullyQualifiedNameView ) || TypeRegistryInternal::isScopeSuffix( fullyQualifiedNameView, foundFullyQualifiedName );
        return bSameEnum ? pLeafInfo : nullptr;
    }

    hashed_string TypeRegistry::findWireTypeNameByHash( const uint32 nameHash ) const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _wireNameTable.findName( nameHash );
    }

    uint64 TypeRegistry::getInheritedCacheInvalidations() const
    {
        shared_lock<spin_lock> lock{ _mutex };
        return _inheritanceCacheBuilder.getRebuiltCount();
    }

    vector<const TypeInfo*> TypeRegistry::collectAliveTypes() const
    {
        vector<const TypeInfo*> listType;
        shared_lock<spin_lock>  lock{ _mutex };
        _registeredTypeTable.collectAlive( listType );
        return listType;
    }

    vector<const EnumInfo*> TypeRegistry::collectEnums() const
    {
        vector<const EnumInfo*> listEnum;
        shared_lock<spin_lock>  lock{ _mutex };
        _registeredEnumTable.collect( listEnum );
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

    hashed_string TypeRegistry::canonicalTypeName( const hashed_string& nameOrFullyQualifiedName ) const
    {
        const TypeInfo* pInfo = findType( nameOrFullyQualifiedName );
        if ( pInfo == nullptr )
            return nameOrFullyQualifiedName;
        return pInfo->getCanonicalName();
    }

    TypeResolver TypeRegistry::makeResolver() const
    {
        return TypeResolver{ this, []( const void* pContext, const hashed_string& name )
        { return static_cast<const TypeRegistry*>( pContext )->findType( name ); } };
    }

    const TypeInfo* TypeRegistry::findStructType( const hashed_string& nameOrFullyQualifiedName ) const
    {
        return makeResolver().findStructType( nameOrFullyQualifiedName );
    }

    template <typename TDesc>
    SW_DEFINE_REGISTRY( DescAutoRegister<TDesc>::getChain, RegistrationChain<DescAutoRegister<TDesc>> )

    template <typename TDesc>
    DescAutoRegister<TDesc>::DescAutoRegister( const TDesc& ( *pGetDesc )() ) noexcept
        : _pGetDesc{ pGetDesc }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    template struct SW_API DescAutoRegister<TypeDesc>;
    template struct SW_API DescAutoRegister<EnumInfoDesc>;
} // namespace sw
