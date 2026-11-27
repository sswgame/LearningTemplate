#include "pch.h"

#include "Engine/Scene/Dev/SceneCookTransform.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct SceneCookTransformInternal
        {
            static constexpr string_view kSceneBin = ".scene.bin";

            /** @brief 이름순이다 — 쿠커가 도는 차례가 모듈 로드 순서에 달리지 않게. */
            static SW_DEFINE_REGISTRATION_LIST( getEntries, const SceneCookTransform, "SceneCookTransform", RegistrationOrder::ByOrderThenName, true )
        };
    } // namespace

    string SceneCookTransform::makeOutputID( string_view cookedScenePath ) const
    {
        using Internal = SceneCookTransformInternal;
        if ( StringUtil::endsWith( cookedScenePath, Internal::kSceneBin, true ) == false )
            return {};
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", cookedScenePath.substr( 0, cookedScenePath.size() - Internal::kSceneBin.size() ), _outputSuffix );
        return string( builder.view() );
    }

    bool SceneCookTransform::registerTransform( const SceneCookTransform& transform )
    {
        if ( transform._name.empty() || transform._outputSuffix.empty() || transform._pTransform == nullptr || transform._pWrite == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneCookTransform.EntryIncomplete", "SceneCookTransform: a transform needs a name, an output suffix and both functions ('%#')", transform._name );
            return false;
        }
        const RegistrationResult result = SceneCookTransformInternal::getEntries().addLogged( &transform, "Scene cook transform", transform._name );
        return result == RegistrationResult::Added || result == RegistrationResult::AlreadyPresent;
    }

    bool SceneCookTransform::unregisterTransform( const SceneCookTransform& transform )
    {
        return SceneCookTransformInternal::getEntries().remove( &transform );
    }

    const vector<const SceneCookTransform*>& SceneCookTransform::getTransforms()
    {
        return SceneCookTransformInternal::getEntries().getItems();
    }

    const SceneCookTransform* SceneCookTransform::findTransform( string_view name )
    {
        return SceneCookTransformInternal::getEntries().findByName( name );
    }
} // namespace sw
