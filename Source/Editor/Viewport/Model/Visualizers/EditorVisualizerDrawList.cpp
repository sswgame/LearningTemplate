#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Core/Math/AABB.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerToggles.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw::editor
{
    void EditorVisualizerDrawList::clear()
    {
        _lines.clear();
        _texts.clear();
        _billboards.clear();
        _gatheredLineCounts.clear();
        _bDebugDrawGathered = false;
    }

    void EditorVisualizerDrawList::addBox( const AABB& box, const EditorVisualizerLine& prototype )
    {
        const float3 corners[] = {
            {box._min._x, box._min._y, box._min._z},
            {box._max._x, box._min._y, box._min._z},
            {box._max._x, box._max._y, box._min._z},
            {box._min._x, box._max._y, box._min._z},
            {box._min._x, box._min._y, box._max._z},
            {box._max._x, box._min._y, box._max._z},
            {box._max._x, box._max._y, box._max._z},
            {box._min._x, box._max._y, box._max._z},
        };
        static constexpr uint32 kEdges[][2] = {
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
        for ( const auto& [fromIndex, toIndex] : kEdges )
        {
            EditorVisualizerLine line = prototype;
            line._from                = corners[fromIndex];
            line._to                  = corners[toIndex];
            _lines.push_back( line );
        }
    }

    void EditorVisualizerDrawList::addLoop( const float3* pPoints, uint32 pointCount, const EditorVisualizerLine& prototype )
    {
        if ( pPoints == nullptr || pointCount < kMinLoopPointCount )
            return;
        for ( uint32 index = 0; index < pointCount; ++index )
        {
            EditorVisualizerLine line = prototype;
            line._from                = pPoints[index];
            line._to                  = pPoints[( index + 1 ) % pointCount];
            _lines.push_back( line );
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
        _gatheredLineCounts.resize( count, 0u );
        for ( uint32 index = 0; index < count; ++index )
        {
            const EditorVisualizerRegistration& registration = Registry::getAt( index );
            if ( registration._pGather == nullptr || toggles.isOn( registration ) == false )
            {
                // 끈 시각화의 도형(큰 내비메시는 선 수만 개)을 붙들지 않는다. 다시 켜면 그 프레임에 새로 모은다.
                if ( index < _retainedList.size() && _retainedList[index]._state != EditorVisualizerRetainedShapes::State::Empty )
                    _retainedList[index] = EditorVisualizerRetainedShapes{ _clock, nullptr };
                continue;
            }
            const size_t lineCountBefore = _lines.size();
            if ( pScopes == nullptr )
            {
                gatherOne( index, registration._pGather, gatherArgs );
            }
            else
            {
                const ScopedFrameProfile scope{ pScopes->getOrCreate( "GT.Editor.sceneView.gather.", index ) };
                gatherOne( index, registration._pGather, gatherArgs );
            }
            _gatheredLineCounts[index] = static_cast<uint32>( _lines.size() - lineCountBefore );
        }
    }

    EditorVisualizerRetainedShapes::EditorVisualizerRetainedShapes( const ClockReference clock, const GatherFunction pGather )
        : _lines{}
        , _texts{}
        , _refreshBudget{ clock }
        , _pGather{ pGather }
        , _inputDigest{ 0 }
        , _gatherLineBegin{ 0 }
        , _gatherTextBegin{ 0 }
        , _state{ State::Empty }
    {
    }

    void EditorVisualizerDrawList::gatherOne( uint32 slot, EditorVisualizerRetainedShapes::GatherFunction pGather, const EditorViewportVisualizerArgs& args )
    {
        while ( _retainedList.size() <= slot )
        {
            _retainedList.emplace_back( _clock, nullptr );
        }
        EditorVisualizerRetainedShapes& retained = _retainedList[slot];
        if ( retained._pGather != pGather )
            retained = EditorVisualizerRetainedShapes{ _clock, pGather }; // 이 자리의 등록 줄이 바뀌었다 — 다른 시각화의 도형을 다시 쓰지 않는다
        _pGatheringRetained = &retained;
        pGather( args, *this );
        _pGatheringRetained = nullptr;
        if ( retained._state != EditorVisualizerRetainedShapes::State::Gathering )
            return;
        retained._refreshBudget.getBudget().stop();
        retained._lines.assign( _lines.begin() + static_cast<ptrdiff_t>( retained._gatherLineBegin ), _lines.end() );
        retained._texts.assign( _texts.begin() + static_cast<ptrdiff_t>( retained._gatherTextBegin ), _texts.end() );
        retained._state = EditorVisualizerRetainedShapes::State::Retained;
    }

    bool EditorVisualizerDrawList::tryReuseGathered( uint64 inputDigest )
    {
        if ( _pGatheringRetained == nullptr )
            return false;
        EditorVisualizerRetainedShapes& retained = *_pGatheringRetained;
        FrameTimeBudget&                budget   = retained._refreshBudget.refill();
        if ( budget.isUnlimited() )
            return false; // 결정적 실행 · 예산 0 — 늘 새로 모으니 사본을 간직하지 않는다
        // 예산은 이 칸의 모으기만 쓰므로, 찼다면 이 창 안에 새로 모은 적이 있다 — 다시 쓰는 도형은 창 길이보다 낡지 않는다.
        const bool bSameInput = retained._state == EditorVisualizerRetainedShapes::State::Retained && retained._inputDigest == inputDigest;
        if ( bSameInput && budget.isExhausted() )
        {
            _lines.insert( _lines.end(), retained._lines.begin(), retained._lines.end() );
            _texts.insert( _texts.end(), retained._texts.begin(), retained._texts.end() );
            return true;
        }
        retained._state           = EditorVisualizerRetainedShapes::State::Gathering;
        retained._inputDigest     = inputDigest;
        retained._gatherLineBegin = _lines.size();
        retained._gatherTextBegin = _texts.size();
        budget.start();
        return false;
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
