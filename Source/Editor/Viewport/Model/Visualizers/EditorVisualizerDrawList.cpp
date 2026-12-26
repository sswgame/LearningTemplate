#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Core/Math/AABB.h"

#include "Editor/Common/ScopedEditorProfile.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerToggles.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    void EditorVisualizerDrawList::clear()
    {
        _listLine.clear();
        _listText.clear();
        _listBillboard.clear();
        _listGatheredLineCount.clear();
        _bDebugDrawGathered = false;
    }

    void EditorVisualizerDrawList::addBox( const AABB& box, const EditorVisualizerLine& prototype )
    {
        const float3 arrCorner[] = {
            {box._min._x, box._min._y, box._min._z},
            {box._max._x, box._min._y, box._min._z},
            {box._max._x, box._max._y, box._min._z},
            {box._min._x, box._max._y, box._min._z},
            {box._min._x, box._min._y, box._max._z},
            {box._max._x, box._min._y, box._max._z},
            {box._max._x, box._max._y, box._max._z},
            {box._min._x, box._max._y, box._max._z},
        };
        static constexpr uint32 kArrEdge[][2] = {
            {0, 1},
            {1, 2},
            {2, 3},
            {3, 0},
            {4, 5},
            {5, 6},
            {6, 7},
            {7, 4},
            {0, 4},
            {1, 5},
            {2, 6},
            {3, 7},
        };
        for ( const auto& [fromIndex, toIndex] : kArrEdge )
        {
            EditorVisualizerLine line = prototype;
            line._from                = arrCorner[fromIndex];
            line._to                  = arrCorner[toIndex];
            _listLine.push_back( line );
        }
    }

    void EditorVisualizerDrawList::addLoop( const float3* pArrPoint, uint32 pointCount, const EditorVisualizerLine& prototype )
    {
        if ( pArrPoint == nullptr || pointCount < kMinLoopPointCount )
            return;
        for ( uint32 index = 0; index < pointCount; ++index )
        {
            EditorVisualizerLine line = prototype;
            line._from                = pArrPoint[index];
            line._to                  = pArrPoint[( index + 1 ) % pointCount];
            _listLine.push_back( line );
        }
    }

    void EditorVisualizerLineSink::drawLine( const float3& from, const float3& to, const float4& color )
    {
        EditorVisualizerLine line{};
        line._from     = from;
        line._to       = to;
        line._color    = color;
        line._statSlot = _statSlot;
        _drawList.addLine( line );
    }

    void EditorVisualizerDrawList::gatherAll( const EditorViewportVisualizerArgs& args, const EditorVisualizerToggles& toggles )
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.sceneView.visualizerGather" );
        clear();
        using Registry = NamedEntryRegistry<EditorVisualizerRegistration>;
        // 편집기를 켜지 않은 실행(헤드리스 테스트)에는 도구 주인이 없다 — 그때는 줄별 구간 없이 모은다.
        EditorRegistrationScopes<EditorVisualizerRegistration>* pScopes       = args._pTools != nullptr ? &args._pTools->getGatherScopes() : nullptr;
        const uint32                                            count         = Registry::getCount();
        EditorViewportVisualizerArgs                            gatherArgs    = args;
        const EditorVisualizerRegistration*                     pSelectedOnly = Registry::find( EditorViewportVisualizerArgs::kSelectedOnlyID );
        gatherArgs._bSelectedOnly                                             = pSelectedOnly != nullptr && toggles.isOn( *pSelectedOnly );
        _listGatheredLineCount.resize( count, 0u );
        for ( uint32 index = 0; index < count; ++index )
        {
            const EditorVisualizerRegistration& registration = Registry::getAt( index );
            if ( registration._pGather == nullptr || toggles.isOn( registration ) == false )
                continue;
            const size_t lineCountBefore = _listLine.size();
            if ( pScopes == nullptr )
            {
                registration._pGather( gatherArgs, *this );
            }
            else
            {
                const ScopedFrameProfile scope{ pScopes->getOrCreate( "GT.Editor.sceneView.gather.", index ) };
                registration._pGather( gatherArgs, *this );
            }
            _listGatheredLineCount[index] = static_cast<uint32>( _listLine.size() - lineCountBefore );
        }
    }

    bool EditorVisualizerDrawList::isDebugTarget( const EditorViewportVisualizerArgs& args, const GameObject& object, const GameObject* pLogicOwner )
    {
        if ( object.isActiveInHierarchy() == false || object.isRenderHidden() )
            return false;
        if ( args._bSelectedOnly == false )
            return true;
        const EditorSelectionSubsystem& selection = editor::EditorFocusUtil::getMainSceneSelection();
        return selection.hasObject( &object ) || selection.hasObject( pLogicOwner );
    }
} // namespace sw::editor
