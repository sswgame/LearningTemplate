#include "pch.h"

#include "Engine/Automation/Watch/AutomationWatchRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AutomationWatchInternal
        {
            /**
             * @brief 밑이 @p baseName 인 살아 있는 오브젝트를 만든 순서(id 오름차순)로 모읍니다. 이름은 오브젝트 저장소처럼 대소문자를 가리지 않는다.
             * @details @p TObject 는 매니저의 상수성을 따른다(`GameObject` · `const GameObject`).
             */
            template <typename TManager, typename TObject>
            static void collectByBaseName( TManager& manager, string_view baseName, vector<TObject*>& outListObject )
            {
                manager.findGameObjectsByBaseName( baseName, outListObject ); // 밑 이름 색인 — 씬을 돌지 않는다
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
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a target must be Name[N] with N a non-negative integer", target } );
                outBaseName = target.substr( 0, open );
                return true;
            }

            /** @brief 고르지 못한 까닭입니다 — 대상(@p pFormat 은 `formatstring` 글꼴)에 무엇을 찾았는지 적는다. */
            template <typename... Args>
            [[nodiscard]] static unexpected<Error> fail( ErrorKind kind, const utf8* pMessage, const utf8* pFormat, Args&&... args )
            {
                utf8 arrDetail[kProblemCapacity]{};
                formatstring( arrDetail, kProblemCapacity, pFormat, std::forward<Args>( args )... );
                return unexpected( Error{ kind, pMessage, string_view( arrDetail ) } );
            }

            /** @brief 고를 수 없다는 실패 줄에 이름을 몇 개까지 적을지입니다. */
            static constexpr size_t kSiblingNameLimit = 4;

            /** @brief 실패 까닭 한 줄의 버퍼 크기입니다. */
            static constexpr uint32 kProblemCapacity = constant::buffer::kMax512;

            template <typename TObject>
            static string describeSiblings( const vector<TObject*>& listObject )
            {
                string text;
                for ( size_t index = 0; index < listObject.size() && index < kSiblingNameLimit; ++index )
                {
                    text += ( index == 0 ? "" : ", " );
                    text += listObject[index]->getName().c_str();
                }
                if ( listObject.size() > kSiblingNameLimit )
                    text += ", ...";
                return text;
            }

            /** @brief 등록된 감시 값(등록 순서 · 이름은 대소문자를 가린다). Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다. 핫 리로드가 올리는 교체 이미지의 같은 이름은 대체한다(`RegistrationReloadScope`). */
            static SW_DEFINE_REGISTRATION_LIST( getRegistrations, const AutomationWatchRegistration, "AutomationWatchRegistry", RegistrationOrder::Insertion, true )
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AutomationWatchRegistry::registerWatch( const AutomationWatchRegistration* pRegistration )
    {
        const bool bInvalidWatchRegistration =
            pRegistration == nullptr || pRegistration->_pName == nullptr ||
            ( pRegistration->_pFunction != nullptr ) + ( pRegistration->_pQueryFunction != nullptr ) + ( pRegistration->_pSceneFunction != nullptr ) != 1;
        if ( bInvalidWatchRegistration )
            return false;
        return AutomationWatchInternal::getRegistrations().addLogged( pRegistration, "Automation watch", pRegistration->_pName ) == RegistrationResult::Added;
    }

    void AutomationWatchRegistry::unregisterWatch( const AutomationWatchRegistration* pRegistration )
    {
        (void)AutomationWatchInternal::getRegistrations().remove( pRegistration ); // 등록되어 있지 않은 감시 값을 빼는 것은 할 일이 없다
    }

    const AutomationWatchRegistration* AutomationWatchRegistry::find( string_view name )
    {
        return AutomationWatchInternal::getRegistrations().findByName( name );
    }

    void AutomationWatchRegistry::collectSceneWatches( string_view group, vector<const AutomationWatchRegistration*>& outListWatch )
    {
        outListWatch.clear();
        for ( const AutomationWatchRegistration* pRegistration : AutomationWatchInternal::getRegistrations().getItems() )
        {
            const string_view name     = pRegistration->_pName;
            const bool        bInGroup = name.size() > group.size() && name.substr( 0, group.size() ) == group && name[group.size()] == '.';
            if ( bInGroup && pRegistration->_pQueryFunction == nullptr && pRegistration->_bWallClock == false )
                outListWatch.push_back( pRegistration );
        }
    }

    bool AutomationWatchRegistry::read( const AutomationWatchRegistration& registration, const AutomationWatchQuery& query, AutomationWatchValue& outValue )
    {
        if ( registration._pQueryFunction != nullptr )
            return registration._pQueryFunction( query, outValue );
        if ( registration._pSceneFunction != nullptr )
            return registration._pSceneFunction( SceneIterationKey{}, query._pManager, outValue );
        return registration._pFunction( query._pManager, outValue );
    }

    void AutomationWatchValue::setEnumValue( const hashed_string& enumTypeFqn, int64 value )
    {
        if ( const utf8* pName = findEnumName( enumTypeFqn, value ); pName != nullptr )
        {
            setText( pName );
            return;
        }
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "%# value %# has no ENUM() name", enumTypeFqn.view(), value );
        setText( text.view() );
    }

    template <typename TObject, typename TManager>
    expected<TObject*> AutomationTarget::findIn( TManager* pManager, string_view target )
    {
        using Internal = AutomationWatchInternal;
        if ( target.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "no target is given" } );
        if ( pManager == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "there is no active scene" } );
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
            return Internal::fail( ErrorKind::NotFound, "no object at that index", "%# (%# live object(s) named %#)", target, listObject.size(), baseName );
        }
        TObject* pObject = pManager->findGameObjectByName( hashed_string( target ) );
        if ( pObject == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no object named", target } );
        // 번호를 적지 않은 이름인데 같은 밑의 오브젝트가 여럿이면 어느 것을 뜻했는지 모른다.
        if ( GameObjectManager::computeBaseName( target ).size() == target.size() )
        {
            Internal::collectByBaseName( *pManager, target, listObject );
            if ( listObject.size() > 1 )
                return Internal::fail( ErrorKind::InvalidArgument, "several objects share the name - pick one with Name[N]", "%# objects are named %# (%#) - %#[0..%#]",
                                       listObject.size(), target, Internal::describeSiblings( listObject ), target, listObject.size() - 1 );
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

    AutomationTargetLookup AutomationTarget::classifyLookupError( const Error& error )
    {
        return error.kind() == ErrorKind::NotFound ? AutomationTargetLookup::Missing : AutomationTargetLookup::Rejected;
    }

    string AutomationTarget::describe( const Error& error )
    {
        if ( error.detail().empty() )
            return string( error.message() );
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "%#: %#", error.message(), error.detail() );
        return string( text.view() );
    }

    string AutomationWatchQuery::describeMissing( const utf8* pWhat ) const
    {
        if ( _pTargetObject == nullptr )
            return _targetProblem;
        utf8 arrProblem[AutomationWatchInternal::kProblemCapacity]{};
        formatstring( arrProblem, AutomationWatchInternal::kProblemCapacity, "'%#' has no %#", _target, pWhat );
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
            query._targetLookup  = AutomationTarget::classifyLookupError( found.error() );
            query._targetProblem = AutomationTarget::describe( found.error() );
        }
        return query;
    }
} // namespace sw
