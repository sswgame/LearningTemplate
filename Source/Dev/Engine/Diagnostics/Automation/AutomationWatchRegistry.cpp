#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/SampleStats.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Data/Reflection/DevEntryExtension.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct AutomationWatchRegistryInternal
        {
            /**
             * @brief 밑이 @p baseName 인 살아 있는 오브젝트를 만든 순서(id 오름차순)로 모읍니다. 이름은 오브젝트 저장소처럼 대소문자를 가리지 않는다.
             * @details @p TObject 는 매니저의 상수성을 따른다(`GameObject` · `const GameObject`).
             */
            template <typename TManager, typename TObject>
            static void collectByBaseName( TManager& manager, string_view baseName, vector<TObject*>& outListObject )
            {
                manager.collectGameObjectsByBaseName( baseName, outListObject ); // 밑 이름 색인 — 씬을 돌지 않는다
                VectorUtil::sort( outListObject, []( const GameObject* pLhs, const GameObject* pRhs )
                { return pLhs->getObjectID() < pRhs->getObjectID(); } );
            }

            /** @brief `Name[N]` 이면 밑과 번호를 나누고 true 입니다. 대괄호가 없으면 false 이고, 대괄호가 있는데 번호가 틀리면 그 까닭(대상은 글)입니다. */
            [[nodiscard]] static expected<bool> splitIndex( string_view target, string_view& outBaseName, int32& outIndex )
            {
                const size_t open = target.find( '[' );
                if ( open == string_view::npos )
                    return false;
                const bool bWellFormed = open > 0 && target.back() == ']' && open + 2 < target.size() &&
                                         StringUtil::parseInt( target.substr( open + 1, target.size() - open - 2 ), outIndex ) && outIndex >= 0;
                if ( bWellFormed == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "a target must be Name[N] with N a non-negative integer", target } );
                outBaseName = target.substr( 0, open );
                return true;
            }

            /** @brief 고르지 못한 까닭입니다 — 대상(@p pFormat 은 `formatstring` 서식)에 무엇을 찾았는지 적는다. */
            template <typename... Args>
            [[nodiscard]] static unexpected<Error> fail( Error::Type type, const utf8* pMessage, const utf8* pFormat, Args&&... args )
            {
                utf8 arrDetail[kProblemCapacity]{};
                formatstring( arrDetail, kProblemCapacity, pFormat, std::forward<Args>( args )... );
                return unexpected( Error{ type, pMessage, string_view( arrDetail ) } );
            }

            /** @brief 고를 수 없다는 실패 줄에 이름을 몇 개까지 적을지입니다. */
            static constexpr size_t kSiblingNameLimit = 4;

            /** @brief 실패 까닭 한 줄의 버퍼 크기입니다. */
            static constexpr uint32 kProblemCapacity = constant::buffer::kMax512;

            template <typename TObject>
            static string describeSiblings( const vector<TObject*>& listObject )
            {
                string                     text;
                const span<TObject* const> listShown( listObject.data(), MathUtil::min( listObject.size(), kSiblingNameLimit ) );
                StringUtil::appendJoined( text, listShown, ", ", []( const TObject* pObject )
                { return string( pObject->getName().c_str() ); } ); // getName 은 값으로 돌려준다 — c_str 만 넘기면 임시가 사라진다
                if ( listObject.size() > kSiblingNameLimit )
                    text += ", ...";
                return text;
            }

            /** @brief `find` 의 까닭을 질의의 결과 종류로 옮깁니다. */
            static AutomationTargetLookup classifyLookupError( const Error& error )
            {
                return error.type() == Error::Type::NotFound ? AutomationTargetLookup::Missing : AutomationTargetLookup::Rejected;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRY( AutomationWatchRegistration::getEntries, RegistrationList<const AutomationWatchRegistration>, RegistrationOrder::Insertion )

    bool AutomationWatchUtil::tryGetScopeMilliseconds( const utf8* pScopeName, bool bPeak, float64& outValue )
    {
        FrameProfilerSubsystem* const pProfiler = engine::EngineScopeUtil::findSubsystem<FrameProfilerSubsystem>();
        if ( pProfiler == nullptr || pProfiler->isEnabled() == false )
            return false;
        const uint32 slot = pProfiler->registerScope( pScopeName );
        outValue          = bPeak ? static_cast<float64>( pProfiler->getPercentileNanos( slot, SampleStats::kPercentMax ) ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond )
                                  : pProfiler->getLastFrameMilliseconds( slot );
        return true;
    }

    void AutomationWatchRegistry::collectSceneWatches( string_view group, vector<const AutomationWatchRegistration*>& outListWatch )
    {
        outListWatch.clear();
        for ( const AutomationWatchRegistration* pRegistration : AutomationWatchRegistration::getEntries().getItems() )
        {
            const string_view name     = pRegistration->_pName;
            const bool        bInGroup = name.size() > group.size() && name.substr( 0, group.size() ) == group && name[group.size()] == '.';
            // 질의 함수 · 대상 · 키가 있어야 읽히는 감시 값은 대상 없는 HUD 줄에서 뺀다. 묶인 감시 값(`PROPERTY( Watch )` · `FUNCTION( Watch )`)은 대상 없이 씬의 첫 컴포넌트를 읽어 남는다(`ReflectedDevEntrySubsystem` 의 `readWatch`)
            const bool bNeedsQuery = pRegistration->_pQueryFunction != nullptr || pRegistration->_bNeedsTarget || pRegistration->_bNeedsKey;
            const bool bPlainRead  = bNeedsQuery == false && pRegistration->_bWallClock == false;
            if ( bInGroup && bPlainRead )
                outListWatch.push_back( pRegistration );
        }
    }

    void AutomationWatchRegistry::collectObjectWatches( const GameObject& object, vector<const AutomationWatchRegistration*>& outListWatch )
    {
        outListWatch.clear();
        const auto addWatch = [&outListWatch]( const string& name )
        {
            const AutomationWatchRegistration* const pWatch = name.empty() ? nullptr : find( name );
            if ( pWatch == nullptr || pWatch->_pBoundFunction == nullptr )
                return;
            if ( pWatch->_bNeedsKey == false && pWatch->_bWallClock == false )
                VectorUtil::addUnique( outListWatch, pWatch ); // 같은 형식의 컴포넌트가 둘이면 첫째만 읽힌다(`ReflectedDevEntrySubsystem` 의 `findTarget`)
        };
        const auto addMethodWatches = [&addWatch]( const TypeInfo& type )
        {
            type.forEachMethod( [&addWatch]( const FunctionInfo& function )
            { addWatch( function._metadata->getEditor()._watch ); } );
        };
        vector<const TypeInfo*> listExtensionType;
        object.forEachComponent( [&addWatch, &addMethodWatches, &listExtensionType]( const Component* pComponent )
        {
            const TypeInfo& type = *pComponent->getTypeInfo();
            type.forEachProperty( [&addWatch]( const PropertyInfo& property )
            { addWatch( property._metadata->getEditor()._watch ); } );
            addMethodWatches( type );
            DevEntryExtensionRegistration::collectExtensionTypes( type, listExtensionType );
            for ( const TypeInfo* const pExtensionType : listExtensionType )
            {
                addMethodWatches( *pExtensionType );
            }
        } );
    }

    const AutomationWatchRegistration* AutomationWatchRegistry::findRegistrationForStep( const AutomationStep& step )
    {
        const expected<AutomationRecordParams> params = step.readPart<AutomationRecordParams>();
        return params.has_value() ? find( params->_watch ) : nullptr;
    }

    bool AutomationWatchRegistry::read( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue )
    {
        bool bRead = false;
        if ( registration._pBoundFunction != nullptr )
            bRead = registration._pBoundFunction( registration, query, outValue );
        else if ( registration._pQueryFunction != nullptr )
            bRead = registration._pQueryFunction( query, outValue );
        else if ( registration._pSceneFunction != nullptr )
            bRead = registration._pSceneFunction( DevSceneIterationAccess::getKey(), query._pManager, outValue );
        else
            bRead = registration._pFunction( query._pManager, outValue );
        // NaN 은 어떤 수 비교도 거짓이라 `differsFrom` 이 통과로 읽고, `<Record>` 는 "nan" 글끼리 같다고 본다. 유한하지 않은 수는 잰 값으로 치지 않는다(`AutomationDeferredValue::publish` 와 같은 규칙).
        const bool bNonFinite = bRead && outValue._bText == false && MathUtil::isFinite( outValue._number ) == false;
        if ( bNonFinite )
        {
            outValue.setText( "감시가 유한하지 않은 수(NaN · 무한)를 냈다" );
            return false;
        }
        return bRead;
    }

    template <typename TObject, typename TManager>
    expected<TObject*> AutomationTarget::findIn( TManager* pManager, string_view target )
    {
        using Internal = AutomationWatchRegistryInternal;
        if ( target.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "no target is given" } );
        if ( pManager == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "there is no active scene" } );
        vector<TObject*>     listObject;
        string_view          baseName;
        int32                index = 0;
        const expected<bool> split = Internal::splitIndex( target, baseName, index );
        if ( split.has_value() == false )
            return unexpected( split.error() );
        if ( *split )
        {
            Internal::collectByBaseName( *pManager, baseName, listObject );
            if ( static_cast<size_t>( index ) < listObject.size() )
                return listObject[static_cast<size_t>( index )];
            return Internal::fail( Error::Type::NotFound, "no object at that index", "%# (%# live object(s) named %#)", target, listObject.size(), baseName );
        }
        TObject* pObject = pManager->findGameObjectByName( hashed_string( target ) );
        if ( pObject == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no object named", target } );
        // 번호를 적지 않은 이름인데 같은 밑의 오브젝트가 여럿이면 어느 것을 뜻했는지 모른다.
        if ( GameObjectManager::computeBaseName( target ).size() == target.size() )
        {
            Internal::collectByBaseName( *pManager, target, listObject );
            if ( listObject.size() > 1 )
            {
                return Internal::fail( Error::Type::InvalidArgument, "several objects share the name - pick one with Name[N]", "%# objects are named %# (%#) - %#[0..%#]",
                                       listObject.size(), target, Internal::describeSiblings( listObject ), target, listObject.size() - 1 );
            }
        }
        return pObject;
    }

    expected<GameObject*> AutomationTarget::find( GameObjectManager* pManager, string_view target )
    {
        return findIn<GameObject>( pManager, target );
    }

    expected<const GameObject*> AutomationTarget::find( const GameObjectManager* pManager, string_view target )
    {
        return findIn<const GameObject>( pManager, target );
    }

    expected<GameObject*> AutomationTarget::findInActiveScene( string_view target )
    {
        return find( engine::ActiveSceneUtil::findActiveObjectManager(), target );
    }

    unexpected<Error> AutomationTarget::failComponent( const utf8* pMessage, string_view target, const TypeInfo* pType )
    {
        return AutomationWatchRegistryInternal::fail( Error::Type::NotFound, pMessage, "'%#' %#", target, pType != nullptr ? pType->_name.c_str() : "(type unloaded)" );
    }

    const GameObject* AutomationWatchQuery::findTargetObject( AutomationWatchValue& outValue ) const
    {
        if ( _pTargetObject == nullptr )
            outValue.setText( _targetProblem );
        return _pTargetObject;
    }

    string AutomationWatchQuery::describeMissing( const utf8* pWhat ) const
    {
        if ( _pTargetObject == nullptr )
            return _targetProblem;
        utf8 arrProblem[AutomationWatchRegistryInternal::kProblemCapacity]{};
        formatstring( arrProblem, AutomationWatchRegistryInternal::kProblemCapacity, "'%#' has no %#", _target, pWhat );
        return string( arrProblem );
    }

    AutomationWatchQuery AutomationWatchQuery::make( const GameObjectManager* pManager, string_view target, string_view key )
    {
        AutomationWatchQuery query;
        query._pManager = pManager;
        query._target   = target;
        query._key      = key;
        if ( target.empty() )
            return query; // 대상이 없는 질의다(`NotGiven`)
        const expected<const GameObject*> found = AutomationTarget::find( pManager, target );
        if ( found.has_value() )
        {
            query._pTargetObject = *found;
            query._targetLookup  = AutomationTargetLookup::Found;
        }
        else
        {
            query._targetLookup  = AutomationWatchRegistryInternal::classifyLookupError( found.error() );
            query._targetProblem = StringUtil::toString( found.error() );
        }
        return query;
    }

    AutomationWatchQuery AutomationWatchQuery::makeForObject( const GameObjectManager& manager, const GameObject& object )
    {
        AutomationWatchQuery query;
        query._pManager      = &manager;
        query._target        = object.getName().c_str(); // 이름 표의 글이라 질의보다 오래 산다
        query._pTargetObject = &object;
        query._targetLookup  = AutomationTargetLookup::Found;
        return query;
    }
} // namespace sw
