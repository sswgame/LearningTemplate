/**
 * @file GroupModifier.cpp
 * @brief 하위 스택을 품는 묶음 모디파이어를 구현합니다. 하위 스택 직렬화는 기본 클래스의 추가 상태 확장 지점(`writeExtraJSON` · `readExtraJSON`)을 쓴다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/GroupModifier.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 경로가 가리키는 모디파이어를 담은 스택입니다(추가 · 삭제 · 위아래 · 켜고 끄기를 거는 스택). 길이 1 이면 @p inoutRoot 입니다.
         * @return `findByPath` 가 nullptr 을 줄 경로면 nullptr 입니다.
         */
        MeshModifierStack* findOwningStack( MeshModifierStack& inoutRoot, const vector<int32>& listPath )
        {
            if ( listPath.empty() )
                return nullptr;
            MeshModifierStack* pStack = &inoutRoot;
            for ( size_t depth = 0; depth + 1 < listPath.size(); ++depth )
            {
                MeshModifier*  pModifier   = pStack->findModifier( listPath[depth] );
                GroupModifier* pDeformable = pModifier != nullptr ? pModifier->asGroup() : nullptr;
                if ( pDeformable == nullptr )
                    return nullptr;
                pStack = &pDeformable->getStack();
            }
            return pStack->findModifier( listPath.back() ) != nullptr ? pStack : nullptr;
        }
    } // namespace

    /** @brief 묶음 모디파이어의 추가 상태(`extra`)입니다. 비면 하위 스택이 없는 묶음입니다. */
    REFLECT()
    struct DeformableExtraParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _stack{}; ///< 하위 스택 문서의 글(`MeshModifierStack::makeJSONText`)
    };

    GroupModifier::GroupModifier()
        : MeshModifier()
        , _stack{}
    {
    }

    MeshModifier* GroupModifier::findByPath( MeshModifierStack& inoutRoot, const vector<int32>& listPath )
    {
        MeshModifierStack* pOwning = findOwningStack( inoutRoot, listPath );
        return pOwning != nullptr ? pOwning->findModifier( listPath.back() ) : nullptr;
    }

    void GroupModifier::applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const
    {
        if ( _stack.getModifierCount() == 0 )
            return;
        const optional<MeshModifierEvaluation> subEvaluation = context.makeChildEvaluation();
        if ( subEvaluation.has_value() )
            _stack.apply( inoutMesh, *subEvaluation );
    }

    expected<void> GroupModifier::writeExtraJSON( const JSONValue& object ) const
    {
        const expected<string> stackText = _stack.makeJSONText( JSONValue::kCompactIndent );
        if ( stackText.has_value() == false )
            return unexpected( stackText.error() );
        DeformableExtraParams extra{};
        extra._stack = *stackText;
        JSONFields::writeProperties( object, extra );
        return {};
    }

    bool GroupModifier::readExtraJSON( const JSONValue& object )
    {
        _stack.clear();
        const auto [extra, bExtraRead] = JSONFields::readProperties<DeformableExtraParams>( object, "deformable extra" );
        if ( bExtraRead == false )
            return false;
        return extra._stack.empty() || _stack.readJSONText( extra._stack );
    }

    SW_GAME_MESH_MODIFIER( GroupModifier, "deformable", "Deformable", "Group", nullopt );
} // namespace sw::editor

#include "GroupModifier.cpp.gen.inl"
