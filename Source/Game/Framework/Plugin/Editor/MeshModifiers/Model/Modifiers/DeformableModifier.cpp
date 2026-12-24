/**
 * @file DeformableModifier.cpp
 * @brief 하위 스택을 품는 묶음 모디파이어를 구현합니다. 하위 스택 직렬화는 기본 클래스의 추가 상태 확장 지점(`writeExtraJSON` · `readExtraJSON`)을 쓴다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifiers/DeformableModifier.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 묶음 모디파이어의 추가 상태(`extra`)입니다. 비면 하위 스택이 없는 묶음입니다. */
    REFLECT()
    struct DeformableExtraParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _stack{}; ///< 하위 스택 문서의 글(`MeshModifierStack::makeJSONText`)
    };
} // namespace sw::editor

namespace sw::editor
{
    DeformableModifier::DeformableModifier()
        : MeshModifier()
        , _stack{}
    {
    }

    MeshModifier* DeformableModifier::findByPath( MeshModifierStack& inoutRoot, const vector<int32>& listPath )
    {
        MeshModifierStack* pOwning = findOwningStack( inoutRoot, listPath );
        return pOwning != nullptr ? pOwning->findModifier( listPath.back() ) : nullptr;
    }

    MeshModifierStack* DeformableModifier::findOwningStack( MeshModifierStack& inoutRoot, const vector<int32>& listPath )
    {
        if ( listPath.empty() )
            return nullptr;
        MeshModifierStack* pStack = &inoutRoot;
        for ( size_t depth = 0; depth + 1 < listPath.size(); ++depth )
        {
            MeshModifier*       pModifier   = pStack->findModifier( listPath[depth] );
            DeformableModifier* pDeformable = pModifier != nullptr ? pModifier->asDeformable() : nullptr;
            if ( pDeformable == nullptr )
                return nullptr;
            pStack = &pDeformable->getStack();
        }
        return pStack->findModifier( listPath.back() ) != nullptr ? pStack : nullptr;
    }

    void DeformableModifier::applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const
    {
        if ( _stack.getModifierCount() == 0 )
            return;
        const optional<MeshModifierEvaluation> subEvaluation = context.makeChildEvaluation();
        if ( subEvaluation.has_value() )
            _stack.apply( inoutMesh, *subEvaluation );
    }

    expected<void> DeformableModifier::writeExtraJSON( const JSONValue& object ) const
    {
        const expected<string> stackText = _stack.makeJSONText( -1 );
        if ( stackText.has_value() == false )
            return unexpected( stackText.error() );
        object.set( "stack" ).setString( *stackText );
        return {};
    }

    bool DeformableModifier::readExtraJSON( const JSONValue& object )
    {
        _stack.clear();
        const auto [extra, bExtraRead] = JSONFields::readProperties<DeformableExtraParams>( object, "deformable extra" );
        if ( bExtraRead == false )
            return false;
        return extra._stack.empty() || _stack.readJSONText( extra._stack );
    }

    SW_MESH_MODIFIER( DeformableModifier, "deformable", "Deformable", "Group", nullopt );
} // namespace sw::editor

#include "DeformableModifier.cpp.gen.inl"
