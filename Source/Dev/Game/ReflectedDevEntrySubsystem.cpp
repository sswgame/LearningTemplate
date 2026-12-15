#include "pch.h"

#include "Dev/Game/ReflectedDevEntrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/PassKey.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ReflectedDevEntryInternal : private KeyIssuer<SceneIterationKey> // 대상 없는 컴포넌트 감시 값이 씬을 돈다 — 감시 값 레지스트리의 씬 감시 값과 같은 자리
        {
            using Entry = ReflectedDevEntrySubsystem::Entry;

            /** @brief 부르거나 읽을 대상 하나입니다. 인스턴스(정적 메서드면 없다)와 그 메서드나 필드다. 못 찾았으면 `_problem` 이 까닭이다. */
            struct Target
            {
                void*               _pInstance{ nullptr };
                const FunctionInfo* _pFunction{ nullptr };
                const PropertyInfo* _pProperty{ nullptr };
                string              _problem{};
            };

            /** @brief 실패 까닭 한 줄입니다(`formatString` 글꼴). */
            template <typename... TArgs>
            static string makeProblem( const utf8* pFormat, TArgs&&... args )
            {
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( pFormat, std::forward<TArgs>( args )... );
                return string( text.view() );
            }

            /** @brief 지금 게임 범위부터(없으면 호스트 범위부터) 위로 올라가며 이름이 @p name 인 초기화된 서브시스템입니다. 없으면 nullptr 입니다. */
            static Subsystem* findSubsystemByName( string_view name )
            {
                vector<Subsystem*>       listSubsystem;
                const ISubsystemLocator* pScope = game::findGameScope();
                if ( pScope == nullptr )
                    pScope = game::internal::findHostSubsystems();
                for ( ; pScope != nullptr; pScope = pScope->getParentScope() )
                {
                    pScope->collectInitializedSubsystems( listSubsystem );
                }
                for ( Subsystem* const pSubsystem : listSubsystem )
                {
                    if ( name == pSubsystem->getSubsystemName() )
                        return pSubsystem;
                }
                return nullptr;
            }

            /** @brief 씬 @p pScene 에서 @p type(파생 포함) 컴포넌트를 가진 오브젝트 가운데 번호가 가장 작은 것입니다. 씬이 없거나 하나도 없으면 nullptr 입니다. */
            static const GameObject* findLowestIDOwner( const GameObjectManager* pScene, const TypeInfo& type )
            {
                const GameObject* pLowest = nullptr;
                if ( pScene == nullptr )
                    return nullptr;
                // 버킷 순회는 차례를 약속하지 않는다 — 실행마다 같은 것을 고르게 오브젝트 번호로 정한다.
                pScene->forEachComponentOfType( issueKey(), &type, [&pLowest]( const Component* pComponent )
                {
                    const GameObject* const pOwner = pComponent->getOwner();
                    if ( pComponent->isPendingDestroy() || pOwner == nullptr )
                        return;
                    if ( pLowest == nullptr || pOwner->getObjectID() < pLowest->getObjectID() )
                        pLowest = pOwner;
                } );
                return pLowest;
            }

            /**
             * @brief @p entry 의 형식과 메서드 · 필드를 이름으로 찾고 인스턴스를 고릅니다. 컴포넌트면 @p pObject 의 그 형식 컴포넌트, @p pObject 가 없으면 씬 @p pScene 에서
             *        오브젝트 번호가 가장 작은 그 형식 컴포넌트입니다. 서브시스템이면 같은 이름의 서브시스템입니다.
             */
            static Target findTarget( const Entry& entry, const GameObject* pObject, const GameObjectManager* pScene )
            {
                Target          target;
                const TypeInfo* pType = TypeRegistry::getBound().findType( entry._typeName );
                if ( pType == nullptr || pType->isAlive() == false )
                {
                    target._problem = makeProblem( "type %# is not loaded", entry._typeName.c_str() );
                    return target;
                }
                if ( entry._bProperty )
                {
                    target._pProperty = pType->findPropertyInHierarchy( entry._memberName );
                    if ( target._pProperty == nullptr )
                    {
                        target._problem = makeProblem( "%# has no property %#", entry._typeName.c_str(), entry._memberName.c_str() );
                        return target;
                    }
                }
                else
                {
                    target._pFunction = pType->findMethodInHierarchy( entry._memberName );
                    if ( target._pFunction == nullptr )
                    {
                        target._problem = makeProblem( "%# has no method %#", entry._typeName.c_str(), entry._memberName.c_str() );
                        return target;
                    }
                    if ( target._pFunction->_metadata->_bStatic != SW_FALSE )
                        return target; // 정적 메서드는 인스턴스가 없다
                }
                if ( entry._bComponent && pObject == nullptr )
                {
                    pObject = findLowestIDOwner( pScene, *pType );
                    if ( pObject == nullptr )
                    {
                        target._problem = makeProblem( "the active scene has no %#", entry._typeName.c_str() );
                        return target;
                    }
                }
                if ( entry._bComponent )
                {
                    for ( Component* const pComponent : pObject->getComponents() )
                    {
                        const TypeInfo* const pComponentType = pComponent != nullptr && pComponent->isPendingDestroy() == false ? pComponent->findCachedTypeInfo() : nullptr;
                        if ( pComponentType != nullptr && pComponentType->isDerivedFrom( pType ) )
                        {
                            target._pInstance = static_cast<void*>( pComponent ); // 기반이 객체 맨 앞이다(`GameObject::addComponent` 가 본다)
                            return target;
                        }
                    }
                    target._problem = makeProblem( "'%#' has no %#", pObject->getName().c_str(), entry._typeName.c_str() );
                    return target;
                }
                Subsystem* const pSubsystem = findSubsystemByName( entry._typeName.c_str() );
                if ( pSubsystem == nullptr )
                {
                    target._problem = makeProblem( "no running subsystem named %#", entry._typeName.c_str() );
                    return target;
                }
                target._pInstance = static_cast<void*>( pSubsystem ); // 기반이 객체 맨 앞이다(`SubsystemCollection::add` 가 본다)
                return target;
            }

            /** @brief 개발 명령 본문입니다(`DevCommandRegistration::_pBoundFunc`). 컴포넌트 명령의 첫 낱말은 오브젝트 이름이다. bool 을 돌려주는 메서드의 false 는 실패다(`exec` 와 같다). `expected<void>` 면 그 오류 글이 실패 까닭이다. */
            static DevCommandResult runCommand( const DevCommandRegistration& command, const vector<string>& listArgument )
            {
                const Entry&      entry   = *static_cast<const Entry*>( command._pContext );
                const GameObject* pObject = nullptr;
                size_t            first   = 0;
                if ( entry._bComponent )
                {
                    const expected<GameObject*> found = AutomationTarget::findInActiveScene( listArgument[0] ); // 사용법 글의 `<object>` 라 입구가 있는지 봤다
                    if ( found.has_value() == false )
                        return DevCommandFailure::make( toString( found.error() ) );
                    pObject = *found;
                    first   = 1;
                }
                const Target target = findTarget( entry, pObject, nullptr ); // 컴포넌트 명령은 오브젝트를 꼭 받았다
                if ( target._problem.empty() == false )
                    return DevCommandFailure::make( target._problem );
                ReflectedValue                           returned;
                const ReflectCallResult                  result = ReflectionInvoke::callWithText( *target._pFunction, target._pInstance, vector<string>( listArgument.begin() + static_cast<ptrdiff_t>( first ), listArgument.end() ), &returned );
                StringBuilder<constant::buffer::kMax256> reply;
                if ( result != ReflectCallResult::Ok )
                {
                    reply.appendFormat( "%#: %#", entry._name, getEnumName( result ) );
                    return DevCommandFailure::make( reply.view() );
                }
                if ( const expected<void>* const pDone = returned.findValue<expected<void>>() )
                {
                    if ( pDone->has_value() )
                        return DevCommandReply::ok( entry._name );
                    reply.appendFormat( "%#: %#", entry._name, pDone->error() );
                    return DevCommandFailure::make( reply.view() );
                }
                reply.appendFormat( "%# %#", entry._name, returned.toText() );
                const bool* const pbReturned = returned.findValue<bool>();
                if ( pbReturned != nullptr && *pbReturned == false )
                    return DevCommandFailure::make( reply.view() );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /**
             * @brief 감시 함수를 부릅니다. 인자 하나를 받는 함수면 단계의 `key` 글 @p key 를 넘긴다(인자 형식으로 바꾸지 못하면 진다).
             *        부르지 못했거나 `optional` 이 비어 값이 없으면 @p outValue 에 까닭을 적고 false 입니다.
             */
            static bool callWatchFunction( const Entry& entry, const Target& target, string_view key, ReflectedValue& outReturned, AutomationWatchValue& outValue )
            {
                const bool bKeyGiven = key.empty() == false;
                if ( ( entry._bTakesKey == SW_TRUE ) != bKeyGiven )
                {
                    outValue.setText( makeProblem( bKeyGiven ? "%# takes no key" : "%# needs a key", entry._name ) );
                    return false;
                }
                vector<string> listArgument;
                if ( bKeyGiven )
                    listArgument.push_back( string( key ) );
                const ReflectCallResult result = ReflectionInvoke::callWithText( *target._pFunction, target._pInstance, listArgument, &outReturned );
                if ( result != ReflectCallResult::Ok )
                {
                    outValue.setText( makeProblem( "%# could not be called: %#", entry._name, getEnumName( result ) ) );
                    return false;
                }
                if ( outReturned.isEmpty() )
                {
                    outValue.setText( bKeyGiven ? makeProblem( "%# has no value for key '%#'", entry._name, key ) : makeProblem( "%# has no value", entry._name ) );
                    return false;
                }
                return true;
            }

            /**
             * @brief 감시 값 본문입니다(`AutomationWatchRegistration::_pBoundFunction`). 수 · bool 은 수로, 그 밖(열거 · 글)은 글로 낸다. 필드는 수 · bool 만 온다(생성 코드가 본다).
             * @details 컴포넌트 감시 값은 `target` 을 적으면 그 오브젝트를 읽고(못 찾으면 값이 없다), 적지 않으면 씬의 첫 컴포넌트를 읽는다(`SW_AUTOMATION_GETTER_WATCH` 자리).
             *          서브시스템 감시 값과 정적 감시 함수는 대상을 받지 않는다 — 실행기는 항목 함수 감시 값의 `target` 을 여기에 맡긴다.
             */
            static bool readWatch( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const Entry&      entry      = *static_cast<const Entry*>( registration._pContext );
                const bool        bTargetSet = query.getTargetLookup() != AutomationTargetLookup::NotGiven;
                const GameObject* pObject    = nullptr;
                if ( bTargetSet && entry._bComponent == SW_FALSE )
                {
                    outValue.setText( makeProblem( "%# reads a subsystem and takes no target", entry._name ) );
                    return false;
                }
                if ( bTargetSet )
                {
                    pObject = query.findTargetObject( outValue );
                    if ( pObject == nullptr )
                        return false; // 까닭은 질의가 적었다
                }
                const Target target = findTarget( entry, pObject, query._pManager );
                if ( target._problem.empty() == false )
                {
                    outValue.setText( target._problem );
                    return false;
                }
                if ( bTargetSet && target._pInstance == nullptr )
                {
                    outValue.setText( makeProblem( "%# is static - it picks its own instance and takes no target", entry._name ) );
                    return false;
                }
                if ( target._pProperty != nullptr )
                {
                    const ReflectBuiltinIndex builtinIndex = target._pProperty->resolveValueFacts( TypeRegistry::getBound() )._builtinIndex;
                    float64                   number       = 0.0;
                    if ( target._pProperty->readObjectNumber( builtinIndex, target._pInstance, number ) == false )
                    {
                        outValue.setText( makeProblem( "property %# is not a number", entry._memberName.c_str() ) );
                        return false;
                    }
                    outValue.setNumber( number );
                    return true;
                }
                ReflectedValue returned;
                if ( callWatchFunction( entry, target, query._key, returned, outValue ) == false )
                    return false;
                float64           number     = 0.0;
                const bool* const pbReturned = returned.findValue<bool>();
                if ( pbReturned != nullptr )
                    outValue.setNumber( *pbReturned ? 1.0 : 0.0 ); // 내장 표의 수 읽기는 bool 을 받지 않는다. 필드 감시 값(`readObjectNumber`) · 손 등록과 같이 1 · 0 이다
                else if ( ReflectBuiltinInfo::readNumber( ReflectBuiltinInfo::findBuiltinIndex( returned._typeName ), returned._value.getRawPointer(), number ) )
                    outValue.setNumber( number );
                else
                    outValue.setText( returned.toText() );
                return true;
            }

            /** @brief 사용법 한 줄입니다 — 이름, 컴포넌트면 `<object>`, 인자마다 `<이름>`(기본값이 있으면 `[이름]`). */
            static string makeUsage( const string& name, const FunctionInfo& function, bool bComponent )
            {
                string usage = name;
                if ( bComponent )
                    usage += " <object>";
                for ( const FunctionParameterInfo& parameter : function._listParameter )
                {
                    const string& label = parameter._name.empty() ? parameter._typeName : parameter._name;
                    usage += parameter.hasDefaultValue() ? " [" : " <";
                    usage += label;
                    usage += parameter.hasDefaultValue() ? "]" : ">";
                }
                return usage;
            }
        };
    } // namespace

    ReflectedDevEntrySubsystem::Entry::Entry() noexcept
        : _name{}
        , _usage{}
        , _help{}
        , _typeName{}
        , _memberName{}
        , _command{ nullptr, nullptr, nullptr, nullptr } // 명령 줄이면 `addModule` 이 글 주소가 정해진 뒤 다시 짓는다
        , _watch{}
        , _bComponent{ SW_FALSE }
        , _bWatch{ SW_FALSE }
        , _bProperty{ SW_FALSE }
        , _bRegistered{ SW_FALSE }
        , _bWallClock{ SW_FALSE }
        , _bTakesKey{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ReflectedDevEntrySubsystem::collectEntries( const TypeInfo& type, bool bComponent, vector<unique_ptr<Entry>>& outListEntry )
    {
        type.forEachMethod( [&type, bComponent, &outListEntry]( const FunctionInfo& function )
        {
            const FunctionEditorMetadata& editor    = function._metadata->getEditor();
            const string* const           arrName[] = { &editor._devCommand, &editor._watch };
            for ( size_t index = 0; index < SW_COUNT_OF( arrName ); ++index )
            {
                if ( arrName[index]->empty() )
                    continue;
                unique_ptr<Entry> entry = make_unique<Entry>();
                entry->_name            = *arrName[index];
                entry->_help            = editor._tooltip;
                entry->_typeName        = type._name;
                entry->_memberName      = function._hashName;
                entry->_bComponent      = bComponent ? SW_TRUE : SW_FALSE;
                entry->_bWatch          = index == 1 ? SW_TRUE : SW_FALSE;
                entry->_bWallClock      = index == 1 && editor._bWallClock == SW_TRUE ? SW_TRUE : SW_FALSE;
                entry->_bTakesKey       = index == 1 && function._listParameter.empty() == false ? SW_TRUE : SW_FALSE; // 생성 코드가 인자를 하나까지만 받는다
                entry->_usage           = ReflectedDevEntryInternal::makeUsage( entry->_name, function, bComponent );
                outListEntry.push_back( std::move( entry ) );
            }
        } );
        type.forEachProperty( [&type, bComponent, &outListEntry]( const PropertyInfo& property )
        {
            const PropertyEditorMetadata& editor = property._metadata->getEditor();
            if ( editor._watch.empty() )
                return;
            unique_ptr<Entry> entry = make_unique<Entry>();
            entry->_name            = editor._watch;
            entry->_help            = editor._tooltip;
            entry->_typeName        = type._name;
            entry->_memberName      = property._name;
            entry->_bComponent      = bComponent ? SW_TRUE : SW_FALSE;
            entry->_bWatch          = SW_TRUE;
            entry->_bProperty       = SW_TRUE;
            entry->_usage           = entry->_name;
            outListEntry.push_back( std::move( entry ) );
        } );
    }

    SubsystemInitResult ReflectedDevEntrySubsystem::initializeSubsystem()
    {
        using PhaseDelegate                   = ModuleRegistrationHostSubsystem::ModulePhaseDelegate;
        ModuleRegistrationHostSubsystem& host = game::getSubsystem<ModuleRegistrationHostSubsystem>();
        _typesRegistered                      = host.subscribeModulePhase( ModulePhase::TypesRegistered, SW_DELEGATE_METHOD( PhaseDelegate, &ReflectedDevEntrySubsystem::addModule, this ) );
        _moduleUnloading                      = host.subscribeModulePhase( ModulePhase::Unloading, SW_DELEGATE_METHOD( PhaseDelegate, &ReflectedDevEntrySubsystem::removeModule, this ) );
        TypeRegistry& registry                = TypeRegistry::getBound();
        // 이 모듈보다 먼저 오른 모듈(엔진 · GameFramework · 키트)의 형식은 알림이 지나갔다 — 지금 있는 모듈을 모두 훑는다.
        vector<hashed_string> listModule;
        registry.forEachType( [&listModule]( const TypeInfo& type )
        {
            if ( VectorUtil::contains( listModule, type._moduleName ) == false )
                listModule.push_back( type._moduleName );
        } );
        for ( const hashed_string& moduleName : listModule )
        {
            addModule( moduleName.c_str() );
        }
        return SubsystemInitResult::Succeeded;
    }

    void ReflectedDevEntrySubsystem::shutdownSubsystem()
    {
        _typesRegistered = Subscription{};
        _moduleUnloading = Subscription{};
        while ( _mapModuleEntry.empty() == false )
        {
            removeModule( _mapModuleEntry.begin()->first );
        }
    }

    void ReflectedDevEntrySubsystem::addModule( string_view moduleName )
    {
        removeModule( moduleName );
        const hashed_string       module( moduleName );
        const TypeInfo* const     pComponentType = Component::StaticType();
        vector<unique_ptr<Entry>> listEntry;
        TypeRegistry::getBound().forEachType( [&]( const TypeInfo& type )
        {
            if ( type._moduleName == module )
                collectEntries( type, pComponentType != nullptr && type.isDerivedFrom( pComponentType ), listEntry );
        } );
        if ( listEntry.empty() )
            return;
        DevCommandRegistrySubsystem* const pCommands = game::findSubsystem<DevCommandRegistrySubsystem>();
        for ( const unique_ptr<Entry>& pEntry : listEntry )
        {
            Entry& entry = *pEntry;
            if ( entry._bWatch )
            {
                entry._watch._pName        = entry._name.c_str();
                entry._watch._pTooltip     = entry._help.c_str();
                entry._watch._bNeedsTarget = false; // 컴포넌트 감시 값도 대상 없이 씬의 첫 컴포넌트를 읽는다(`readWatch`)
                entry._watch._bNeedsKey    = entry._bTakesKey == SW_TRUE;
                // 벽시계 감시 값은 활동 수가 없다 — 반사 함수 하나로는 진척 수를 낼 수 없어 그 대기는 시한(`timeoutWall`)만 본다.
                entry._watch._bWallClock     = entry._bWallClock == SW_TRUE;
                entry._watch._source         = AutomationReadSource::Simulation;
                entry._watch._pBoundFunction = &ReflectedDevEntryInternal::readWatch;
                entry._watch._pContext       = &entry;
                entry._bRegistered           = AutomationWatchRegistry::registerEntry( &entry._watch ) ? SW_TRUE : SW_FALSE; // 겹친 이름은 등록이 오류로 남긴다
            }
            else if ( pCommands != nullptr )
            {
                // 칸을 하나씩 고치지 않고 줄을 통째로 짓는다 — 받는 인자 개수는 생성자가 사용법 글에서 구한다.
                entry._command     = DevCommandRegistration{ entry._name.c_str(), entry._usage.c_str(), entry._help.c_str(), nullptr, nullptr, &ReflectedDevEntryInternal::runCommand, &entry };
                entry._bRegistered = pCommands->registerEntry( &entry._command ) ? SW_TRUE : SW_FALSE;
            }
        }
        _mapModuleEntry[string( moduleName )] = std::move( listEntry );
    }

    void ReflectedDevEntrySubsystem::removeModule( string_view moduleName )
    {
        const auto it = _mapModuleEntry.find( string( moduleName ) );
        if ( it == _mapModuleEntry.end() )
            return;
        DevCommandRegistrySubsystem* const pCommands = game::findSubsystem<DevCommandRegistrySubsystem>();
        for ( const unique_ptr<Entry>& pEntry : it->second )
        {
            if ( pEntry->_bRegistered == SW_FALSE )
                continue;
            if ( pEntry->_bWatch )
                AutomationWatchRegistry::unregisterEntry( &pEntry->_watch );
            else if ( pCommands != nullptr )
                pCommands->unregisterEntry( &pEntry->_command );
        }
        _mapModuleEntry.erase( it );
    }

    SW_MODULE_SUBSYSTEM( Process, Process, ReflectedDevEntrySubsystem, ReflectedDevEntrySubsystem );
} // namespace sw
