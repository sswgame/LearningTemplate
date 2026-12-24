/**
 * @file SceneStatDebugSections.cpp
 * @brief 디버그 HUD 의 씬 통계(`levels` · `components`)와 대상 위에 글을 적는 `labels` 섹션입니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct SceneStatDebugSectionsInternal
        {
            static constexpr int32   kLevelSectionOrder     = 41;
            static constexpr int32   kComponentSectionOrder = 42;
            static constexpr int32   kRenderSectionOrder    = 43;
            static constexpr int32   kSceneSectionOrder     = 44;
            static constexpr int32   kNavSectionOrder       = 45;
            static constexpr int32   kLabelSectionOrder     = 225;
            static constexpr size_t  kMaxComponentTypes     = 12;
            static constexpr float32 kLabelHeight           = 2.0f; ///< 대상 자리 위(m)에 글을 띄운다
            static constexpr float32 kLabelBlue             = 0.3f; ///< 노란 글자의 파랑 성분

            struct LevelCount
            {
                string _name;
                uint32 _objectCount{ 0 };
                uint32 _componentCount{ 0 };
            };

            struct TypeCount
            {
                hashed_string _name;
                uint32        _count{ 0 };
            };

            /** @brief 씬 구조가 바뀔 때만 다시 세는 값입니다(HUD 가 갱신마다 씬을 돌지 않게). */
            struct SceneCount
            {
                uint64             _structureGeneration{ 0 };
                uint32             _objectCount{ 0 };
                uint32             _componentCount{ 0 };
                uint32             _loadedLevelCount{ 0 }; ///< 다 선 레벨이 늘면 그 레벨의 오브젝트를 다시 센다
                vector<LevelCount> _listLevel;
                vector<TypeCount>  _listType;
            };

            static const SceneCount& countScene( const SceneIterationKey& key, const GameObjectManager& manager )
            {
                static thread_local SceneCount s_count{};
                const SceneSubLevelSubsystem&  subLevels  = manager.getSubsystem<SceneSubLevelSubsystem>();
                const uint64                   generation = manager.getStructureGeneration();
                vector<string>                 listLevelName;
                subLevels.collectSubLevelNames( listLevelName );
                const uint32 loadedCount = subLevels.getLoadedSubLevelCount();
                const bool   bSameLevels = s_count._listLevel.size() == listLevelName.size() && s_count._loadedLevelCount == loadedCount;
                if ( s_count._structureGeneration == generation && bSameLevels )
                    return s_count;

                s_count                      = SceneCount{};
                s_count._structureGeneration = generation;
                s_count._loadedLevelCount    = loadedCount;
                for ( const string& name : listLevelName )
                {
                    s_count._listLevel.push_back( LevelCount{ name, 0, 0 } );
                }
                manager.forEachGameObject( key, [&subLevels]( const GameObject* pObject )
                {
                    if ( pObject == nullptr )
                        return;
                    const uint32 componentCount = static_cast<uint32>( pObject->getComponentCount() );
                    ++s_count._objectCount;
                    s_count._componentCount += componentCount;
                    for ( LevelCount& level : s_count._listLevel )
                    {
                        if ( subLevels.isObjectInSubLevel( level._name, pObject->getObjectID() ) == false )
                            continue;
                        ++level._objectCount;
                        level._componentCount += componentCount;
                    }
                    pObject->forEachComponent( []( const Component* pComponent )
                    { addType( s_count._listType, pComponent->getTypeInfo()->_name ); } );
                } );
                // 순회 차례는 실행마다 다르다 — 많은 것 먼저, 같으면 이름순으로 고정한다.
                VectorUtil::sort( s_count._listType, []( const TypeCount& left, const TypeCount& right )
                {
                    if ( left._count != right._count )
                        return left._count > right._count;
                    return string_view( left._name.c_str() ) < string_view( right._name.c_str() );
                } );
                return s_count;
            }

            static void addType( vector<TypeCount>& listType, const hashed_string& name )
            {
                for ( TypeCount& type : listType )
                {
                    if ( type._name == name )
                    {
                        ++type._count;
                        return;
                    }
                }
                listType.push_back( TypeCount{ name, 1 } );
            }

            static void writeLevels( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount&             count     = countScene( writer.getSceneIterationKey(), *pManager );
                const SceneSubLevelSubsystem& subLevels = pManager->getSubsystem<SceneSubLevelSubsystem>();
                writer.addLineFormat( "objects", "%#", count._objectCount );
                writer.addLineFormat( "components", "%#", count._componentCount );
                writer.addLineFormat( "sublevels loaded", "%#", subLevels.getLoadedSubLevelCount() );
                writer.addLineFormat( "sublevels total", "%#", subLevels.getSubLevelCount() );
                for ( const LevelCount& level : count._listLevel )
                {
                    SubLevelState state{};
                    if ( subLevels.findSubLevelState( level._name, state ) == false )
                        continue;
                    const DebugHUDLineStyle style = state == SubLevelState::Failed ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral;
                    writer.addLine( level._name, getEnumName( state ), style );
                    string label = level._name;
                    label += " objects";
                    writer.addLineFormat( label, "%#", level._objectCount );
                    label = level._name;
                    label += " components";
                    writer.addLineFormat( label, "%#", level._componentCount );
                }
            }

            static void writeComponents( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount& count = countScene( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "types", "%#", static_cast<uint32>( count._listType.size() ) );
                for ( size_t index = 0; index < count._listType.size() && index < kMaxComponentTypes; ++index )
                {
                    writer.addLineFormat( count._listType[index]._name.c_str(), "%#", count._listType[index]._count );
                }
            }

            static const GameObject* findTarget()
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                return pManager != nullptr ? GameplayDebugTarget::findTargetObject( *pManager ) : nullptr;
            }

            static void writeLabels( DebugHUDSectionWriter& writer )
            {
                const GameObject* const pTarget = findTarget();
                if ( pTarget == nullptr )
                {
                    writer.addLine( "target", "none (debug.target, debug.pick)" );
                    return;
                }
                writer.addLine( "target", pTarget->getName().c_str() );
                writer.addLineFormat( "id", "%#", pTarget->getObjectID() );
                const SceneComponent* const pRoot = pTarget->getPrimarySceneComponent();
                if ( pRoot != nullptr )
                {
                    const float3 position = pRoot->getWorldPosition();
                    writer.addLineFormat( "position", "%.2f %.2f %.2f", position._x, position._y, position._z );
                }
            }

            static void drawLabels( const DebugHUDSectionDraw& draw )
            {
                const GameObject* const     pTarget = findTarget();
                const SceneComponent* const pRoot   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                    return;
                string text{ pTarget->getName().c_str() };
                pTarget->forEachComponent( [&text]( const Component* pComponent )
                {
                    text += "\n";
                    text += pComponent->getTypeInfo()->_name.c_str();
                } );
                const float3 position = pRoot->getWorldPosition() + float3( 0.0f, kLabelHeight, 0.0f );
                draw._queue.drawText( position, text, float4( 1.0f, 1.0f, kLabelBlue, 1.0f ) );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( levels, "levels", "Levels and sublevels", SceneStatDebugSectionsInternal::kLevelSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeLevels );
    SW_DEBUG_HUD_SECTION( components, "components", "Component types", SceneStatDebugSectionsInternal::kComponentSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeComponents );
    SW_DEBUG_HUD_CATEGORY( labels, "labels", "Debug target labels (world text)", SceneStatDebugSectionsInternal::kLabelSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeLabels,
                           &SceneStatDebugSectionsInternal::drawLabels, nullptr );
    // 줄 본문 없이 감시 값 묶음만 보인다(묶음에 값이 늘면 섹션에도 는다)
    SW_DEBUG_HUD_CATEGORY( renderstats, "renderstats", "Renderer counters", SceneStatDebugSectionsInternal::kRenderSectionOrder, DebugHUDSectionFlag::kNone, nullptr, nullptr, "Render" );
    SW_DEBUG_HUD_CATEGORY( scenestats, "scenestats", "Scene counters", SceneStatDebugSectionsInternal::kSceneSectionOrder, DebugHUDSectionFlag::kNone, nullptr, nullptr, "Scene" );
    SW_DEBUG_HUD_CATEGORY( navstats, "navstats", "Navigation counters", SceneStatDebugSectionsInternal::kNavSectionOrder, DebugHUDSectionFlag::kNone, nullptr, nullptr, "Nav" );
} // namespace sw
