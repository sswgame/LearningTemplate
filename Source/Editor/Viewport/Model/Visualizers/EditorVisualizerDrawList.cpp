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
            {
                // 끈 시각화의 도형(큰 내비메시는 선 수만 개)을 붙들지 않는다. 다시 켜면 그 프레임에 새로 모은다.
                if ( index < _listRetained.size() && _listRetained[index]._state != EditorVisualizerRetainedShapes::State::Empty )
                    _listRetained[index] = EditorVisualizerRetainedShapes{ _clock, nullptr };
                continue;
            }
            const size_t lineCountBefore = _listLine.size();
            if ( pScopes == nullptr )
            {
                gatherOne( index, registration._pGather, gatherArgs );
            }
            else
            {
                const ScopedFrameProfile scope{ pScopes->getOrCreate( "GT.Editor.sceneView.gather.", index ) };
                gatherOne( index, registration._pGather, gatherArgs );
            }
            _listGatheredLineCount[index] = static_cast<uint32>( _listLine.size() - lineCountBefore );
        }
    }

    EditorVisualizerRetainedShapes::EditorVisualizerRetainedShapes( const ClockReference clock, const GatherFunction pGather )
        : _listLine{}
        , _listText{}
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
        while ( _listRetained.size() <= slot )
        {
            _listRetained.emplace_back( _clock, nullptr );
        }
        EditorVisualizerRetainedShapes& retained = _listRetained[slot];
        if ( retained._pGather != pGather )
            retained = EditorVisualizerRetainedShapes{ _clock, pGather }; // 이 자리의 등록 줄이 바뀌었다 — 다른 시각화의 도형을 다시 쓰지 않는다
        _pGatheringRetained = &retained;
        pGather( args, *this );
        _pGatheringRetained = nullptr;
        if ( retained._state != EditorVisualizerRetainedShapes::State::Gathering )
            return;
        retained._refreshBudget.getBudget().stop();
        retained._listLine.assign( _listLine.begin() + static_cast<ptrdiff_t>( retained._gatherLineBegin ), _listLine.end() );
        retained._listText.assign( _listText.begin() + static_cast<ptrdiff_t>( retained._gatherTextBegin ), _listText.end() );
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
            _listLine.insert( _listLine.end(), retained._listLine.begin(), retained._listLine.end() );
            _listText.insert( _listText.end(), retained._listText.begin(), retained._listText.end() );
            return true;
        }
        retained._state           = EditorVisualizerRetainedShapes::State::Gathering;
        retained._inputDigest     = inputDigest;
        retained._gatherLineBegin = _listLine.size();
        retained._gatherTextBegin = _listText.size();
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
