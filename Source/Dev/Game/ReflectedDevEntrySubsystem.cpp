#include "pch.h"

#include "Dev/Game/ReflectedDevEntrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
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
        struct ReflectedDevEntryInternal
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

            /** @brief @p entry 의 형식과 메서드 · 필드를 이름으로 찾고, 컴포넌트면 @p pObject 에서 그 형식의 컴포넌트를, 서브시스템이면 같은 이름의 서브시스템을 고릅니다. */
            static Target findTarget( const Entry& entry, const GameObject* pObject )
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
                if ( entry._bComponent )
                {
                    if ( pObject == nullptr )
                    {
                        target._problem = "no object is given";
                        return target;
                    }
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

            /** @brief 개발 명령 본문입니다(`DevCommandRegistration::_pBoundFunc`). 컴포넌트 명령의 첫 낱말은 오브젝트 이름이다. bool 을 돌려주는 메서드의 false 는 실패다(`exec` 와 같다). */
            static DevCommandResult runCommand( const DevCommandRegistration& command, const vector<string>& listArgument )
            {
                const Entry&      entry   = *static_cast<const Entry*>( command._pContext );
                const GameObject* pObject = nullptr;
                size_t            first   = 0;
                if ( entry._bComponent )
                {
                    if ( listArgument.empty() )
                        return DevCommandFailure::invalidArguments();
                    pObject = engine::findActiveObject( hashed_string( listArgument[0] ) );
                    if ( pObject == nullptr )
                        return DevCommandFailure::make( makeProblem( "no object named '%#' in the active scene", listArgument[0] ) );
                    first = 1;
                }
                const Target target = findTarget( entry, pObject );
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
                reply.appendFormat( "%# %#", entry._name, returned.toText() );
                const bool* const pbReturned = returned.findValue<bool>();
                if ( pbReturned != nullptr && *pbReturned == false )
                    return DevCommandFailure::make( reply.view() );
                return DevCommandReply::ok( string( reply.view() ) );
            }

            /** @brief 감시 값 본문입니다(`AutomationWatchRegistration::_pBoundFunction`). 수 · bool 은 수로, 그 밖(열거 · 글)은 글로 낸다. 필드는 수 · bool 만 온다(생성 코드가 본다). */
            static bool readWatch( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const Entry& entry = *static_cast<const Entry*>( registration._pContext );
                if ( entry._bComponent && query.findTargetObject( outValue ) == nullptr )
                    return false; // 까닭은 질의가 적었다
                const Target target = findTarget( entry, query.findTargetObject() );
                if ( target._problem.empty() == false )
                {
                    outValue.setText( target._problem );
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
                if ( ReflectionInvoke::callWithText( *target._pFunction, target._pInstance, {}, &returned ) != ReflectCallResult::Ok || returned.isEmpty() )
                {
                    outValue.setText( "the watch function could not be called" );
                    return false;
                }
                float64 number = 0.0;
                if ( ReflectBuiltinInfo::readNumber( ReflectBuiltinInfo::findBuiltinIndex( returned._typeName ), returned._value.getRawPointer(), number ) )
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
        , _command{}
        , _watch{}
        , _bComponent{ SW_FALSE }
        , _bWatch{ SW_FALSE }
        , _bProperty{ SW_FALSE }
        , _bRegistered{ SW_FALSE }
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
        TypeRegistry& registry = TypeRegistry::getBound();
        _typesRegistered       = registry.subscribeModuleTypesRegistered( SW_DELEGATE_METHOD( TypeRegistry::ModuleUnloadingDelegate, &ReflectedDevEntrySubsystem::addModule, this ) );
        _moduleUnloading       = registry.subscribeModuleUnloading( SW_DELEGATE_METHOD( TypeRegistry::ModuleUnloadingDelegate, &ReflectedDevEntrySubsystem::removeModule, this ) );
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
                entry._watch._pName          = entry._name.c_str();
                entry._watch._pTooltip       = entry._help.c_str();
                entry._watch._bNeedsTarget   = entry._bComponent;
                entry._watch._source         = AutomationReadSource::Simulation;
                entry._watch._pBoundFunction = &ReflectedDevEntryInternal::readWatch;
                entry._watch._pContext       = &entry;
                entry._bRegistered           = AutomationWatchRegistry::registerEntry( &entry._watch ) ? SW_TRUE : SW_FALSE; // 겹친 이름은 등록이 오류로 남긴다
            }
            else if ( pCommands != nullptr )
            {
                entry._command._pName      = entry._name.c_str();
                entry._command._pUsage     = entry._usage.c_str();
                entry._command._pHelp      = entry._help.c_str();
                entry._command._pBoundFunc = &ReflectedDevEntryInternal::runCommand;
                entry._command._pContext   = &entry;
                entry._bRegistered         = pCommands->registerEntry( &entry._command ) ? SW_TRUE : SW_FALSE;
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
