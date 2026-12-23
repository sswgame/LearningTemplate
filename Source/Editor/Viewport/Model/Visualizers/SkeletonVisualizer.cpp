/**
 * @file SkeletonVisualizer.cpp
 * @brief 스켈레탈 유닛의 본(부모-자식 선분)과 소켓(세 축)을 지금 포즈에서 모읍니다(언리얼 Show > Bones · Sockets, Godot Skeleton3D 기즈모).
 * @details "선택만" 토글(`debug_selected_only`)이 켜져 있으면 고른 오브젝트만 그리고 소켓 이름도 붙인다. 전체를 볼 때는 이름이 겹쳐 선만 긋는다.
 */
#include "pch.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Character/CharacterDataCache.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct SkeletonVisualizerInternal
        {
            static constexpr int32   kSelectedOnlyOrder = 105;  ///< "선택만" 토글 — 그것이 거르는 시각화들 앞
            static constexpr int32   kSkeletonOrder     = 110;  ///< 콜라이더(100) 다음
            static constexpr float32 kSocketAxisLength  = 0.1f; ///< 소켓 축 길이(m)
            static constexpr float4  kBoneColor{ 0.85f, 0.85f, 0.95f, 1.0f };

            static void gatherBones( const SkeletalMeshComponent& unit, EditorVisualizerDrawList& outDrawList )
            {
                const vector<int32>&    listParent = unit.getSkeleton().getParentIndices();
                const vector<float4x4>& listModel  = unit.getModelSpaceTransforms();
                const float4x4          world      = unit.getWorldMatrix();
                EditorVisualizerLine    line{};
                line._color    = kBoneColor;
                line._statSlot = EditorVisualizerStatSlot::Bone;
                for ( size_t bone = 0; bone < listModel.size() && bone < listParent.size(); ++bone )
                {
                    const int32 parent = listParent[bone];
                    if ( parent < 0 )
                        continue; // 루트 본은 이을 부모가 없다
                    line._from = ( listModel[static_cast<size_t>( parent )] * world ).getTranslation();
                    line._to   = ( listModel[bone] * world ).getTranslation();
                    outDrawList.addLine( line );
                }
            }

            static void addSocket( const float4x4& world, const hashed_string& name, bool bNamed, EditorVisualizerDrawList& outDrawList )
            {
                EditorVisualizerLine prototype{};
                prototype._statSlot = EditorVisualizerStatSlot::Socket;
                EditorVisualizerGeometryUtil::appendAxes( outDrawList._listLine, world.getTranslation(), world.getRotationLossy(), kSocketAxisLength, prototype );
                if ( bNamed )
                    outDrawList._listText.push_back( EditorVisualizerText{ world.getTranslation(), prototype._color, string( name.c_str() ) } );
            }

            /** @brief 스켈레톤이 정한 소켓과 소켓 표(`SocketSetComponent`)의 항목입니다. 표는 플레이 전이라 컴포넌트가 아직 읽지 않았어도 경로로 받는다. */
            static void gatherSockets( const GameObject& object, const SceneComponent& frame, const SkeletalMeshComponent* pUnit, bool bNamed,
                                       EditorVisualizerDrawList& outDrawList )
            {
                const float4x4 frameWorld = frame.getWorldMatrix();
                float4x4       unitTransform;
                if ( pUnit != nullptr )
                {
                    for ( const SkeletonSocket& socket : pUnit->getSkeleton().getSockets() )
                    {
                        if ( pUnit->findSkeletonSocketTransform( socket._name, unitTransform ) )
                            addSocket( unitTransform * frameWorld, socket._name, bNamed, outDrawList );
                    }
                }
                const SocketSetComponent* pSockets = object.getComponent<SocketSetComponent>();
                if ( pSockets == nullptr )
                    return;
                const PropertyInfo& pathProperty = SocketSetComponent::StaticType()->requireCodeProperty( hashed_string( "_socketSetPath" ) );
                const auto          sockets      = pathProperty.getValuePointer<AssetRef<SocketSet>>( pSockets )->acquire();
                if ( sockets == nullptr )
                    return;
                for ( const SocketDef& socket : sockets->getSockets() )
                {
                    const optional<float4x4> tableTransform = SocketSetComponent::computeUnitTransform( *sockets, socket, pUnit );
                    if ( tableTransform.has_value() )
                        addSocket( *tableTransform * frameWorld, socket._name, bNamed, outDrawList );
                }
            }

            static void gather( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
            {
                if ( args._pObjectManager == nullptr )
                    return;
                const GameObjectManager& manager = *args._pObjectManager;
                manager.forEachComponentOfType<SkeletalMeshComponent>( DevSceneIterationAccess::getKey(), [&]( const SkeletalMeshComponent* pUnit )
                {
                    if ( EditorVisualizerDrawList::isDebugTarget( args, pUnit->getOwner() ) )
                        gatherBones( *pUnit, outDrawList );
                } );
                // 소켓은 유닛이 없는 오브젝트(문 · 레버)에도 있어 오브젝트 단위로 돈다.
                manager.forEachGameObject( DevSceneIterationAccess::getKey(), [&]( const GameObject* pObject )
                {
                    const SkeletalMeshComponent* pUnit  = pObject->getComponent<SkeletalMeshComponent>();
                    const SceneComponent*        pFrame = pUnit != nullptr ? pUnit : pObject->getPrimarySceneComponent();
                    if ( pFrame != nullptr && EditorVisualizerDrawList::isDebugTarget( args, *pObject ) )
                        gatherSockets( *pObject, *pFrame, pUnit, args._bSelectedOnly, outDrawList );
                } );
            }
        };
    } // namespace

    SW_EDITOR_VISUALIZER_GATHER( SelectedOnly, EditorViewportVisualizerArgs::kSelectedOnlyID, SkeletonVisualizerInternal::kSelectedOnlyOrder, ::sw::editor::EditorIconName{},
                                 SW_LOCKEYREF( "EdVisualizer", "SelectedOnlyLabel" ), SW_LOCKEYREF( "EdVisualizer", "SelectedOnlyTip" ), true, nullptr );
    SW_EDITOR_VISUALIZER_GATHER( Skeleton, "skeleton", SkeletonVisualizerInternal::kSkeletonOrder, SW_EDITOR_ICON_NAME( "Skeleton" ), SW_LOCKEYREF( "EdVisualizer", "SkeletonLabel" ),
                                 SW_LOCKEYREF( "EdVisualizer", "SkeletonTip" ), false, &SkeletonVisualizerInternal::gather );
} // namespace sw::editor
