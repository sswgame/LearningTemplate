/**
 * @file EditorVisualizerDrawList.h
 * @brief 뷰포트 시각화가 모은 도형 값 목록(선 · 글자)입니다. 모으는 쪽(Model, 컴포넌트를 읽는다)이 채우고 그리는 쪽(View, `EditorViewportVisualizer::drawAll`)은 이 값만 읽습니다.
 * @details 언리얼의 컴포넌트 비주얼라이저가 `FPrimitiveDrawInterface` 에 선 · 점 값을 넘기고 그리기는 렌더 쪽이 하는 가름과 같다. ImGui 를 모른다.
 *          테마 색은 그리는 쪽이 푼다 — 값에는 색 역할(`EditorVisualizerColorRole`)만 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/EditorRefreshBudget.h"
#include "Editor/Shell/GUI/Theme/Model/EditorComponentIconRow.h"

#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AABB;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    struct EditorViewportVisualizerArgs;
    struct EditorVisualizerDrawList;
    class EditorVisualizerToggles;

    /**
     * @brief 선 색을 어디서 정하는지입니다. `Explicit` 이 아니면 그리는 쪽이 테마 색으로 풀고 값의 `_color` 알파를 곱한다(값에는 테마가 없다).
     * @details 토큰 하나로 정해지는 역할은 열거자에 토큰을 적는다(`Color`). 나머지 셋은 그리는 쪽이 따로 푼다.
     */
    ENUM()
    enum class EditorVisualizerColorRole : uint8
    {
        Explicit, ///< 값의 `_color` 를 그대로 쓴다
        ColliderWire     ENUMERATOR( Color = "Viewport.ColliderWire" ),
        CameraWire       ENUMERATOR( Color = "Viewport.CameraWire" ),
        SelectionOutline ENUMERATOR( Color = "Viewport.SelectionOutline" ),
        Hover, ///< 테마 뷰포트 호버 색(강조색에서 만든다 — `EditorThemeUtil::getViewportHoverColor`)
        AxisX ENUMERATOR( Color = "Viewport.AxisX" ),
        AxisY ENUMERATOR( Color = "Viewport.AxisY" ),
        AxisZ ENUMERATOR( Color = "Viewport.AxisZ" ),
        ThemeToken, ///< 값의 `_themeKey`(테마 토큰 이름, 예 `Viewport.Label`) — 확장 시각화가 제 토큰을 쓴다
    };

    /** @brief 그린 선 · 글자를 셀 통계 칸(`EditorVisualizerStats::_arrDrawnCount`)입니다. 통계는 화면에 실제로 그린 수(근평면에서 다 잘린 것은 빼고)라 그리는 쪽이 센다. */
    ENUM()
    enum class EditorVisualizerStatSlot : uint8
    {
        None,
        PhysicsShape,
        NavMesh,
        DebugDraw,
        Bone,
        Socket,
        AISense,
        AIPath,
        AIState,
        Count,
    };

    /** @brief 월드 선분 하나입니다. */
    struct EditorVisualizerLine
    {
        float3                    _from{};
        float3                    _to{};
        float4                    _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        float32                   _thickness{ 1.5f };
        EditorVisualizerColorRole _colorRole{ EditorVisualizerColorRole::Explicit };
        EditorVisualizerStatSlot  _statSlot{ EditorVisualizerStatSlot::None };
        EditorThemeColorKey       _themeKey{}; ///< `ThemeToken` 역할의 테마 토큰 이름(`SW_THEME_COLOR_KEY`)
    };

    /** @brief 그리는 쪽이 이번 프레임에 그은 배지의 화면 자리입니다. 피커가 레이 피킹보다 먼저 본다(배지가 맞으면 그 컴포넌트를 고른다). */
    struct EditorVisualizerScreenBillboard
    {
        uint64  _objectID{ 0 };
        uint64  _componentID{ 0 };
        float2  _screen{};       ///< 배지 가운데(캔버스 화면 좌표)
        float32 _radius{ 0.0f }; ///< 배지 반지름(픽셀 — DPI 배율을 먹였다)
        uint32  _codePoint{ 0 }; ///< 넘긴 글리프의 코드 포인트. 글이 한 글자가 아니면(무효 메모리를 읽은 쓰레기 문자열) 0 — 감시 값 `Editor.BillboardIcon`
    };

    /**
     * @struct EditorVisualizerDrawList
     * @brief 한 프레임에 모은 시각화 도형입니다. 뷰포트가 값으로 들고 프레임마다 `clear` 해 다시 쓴다(용량은 남는다).
     */
    REFLECT( DevReflect )
    struct SW_EDITOR_API EditorVisualizerDrawList
    {
        REFLECT_BODY( DevReflect );
        /** @brief 월드 위치에 그리는 글자 하나입니다. */
        struct Text
        {
            float3                    _position{};
            float4                    _color{ 1.0f, 1.0f, 1.0f, 1.0f };
            string                    _text;
            EditorVisualizerStatSlot  _statSlot{ EditorVisualizerStatSlot::None };
            bool                      _bShadow{ true };
            EditorVisualizerColorRole _colorRole{ EditorVisualizerColorRole::Explicit };
            EditorThemeColorKey       _themeKey{}; ///< `ThemeToken` 역할의 테마 토큰 이름(`SW_THEME_COLOR_KEY`)
        };

        /**
         * @brief 메시가 없는 컴포넌트(빛 · 카메라 · 오디오 …)의 아이콘 배지 하나입니다 — 언리얼 `UBillboardComponent` · 유니티 Gizmo 아이콘 · Godot 3D 기즈모 아이콘 자리.
         * @details 모으는 쪽(빌보드 시각화)이 캔버스 안에 보이는 것만 오브젝트마다 하나 낸다. 그리는 쪽이 배지를 긋고 그 화면 자리를 `EditorVisualizerScreenBillboard` 로 남겨 클릭 선택이 쓴다.
         */
        struct Billboard
        {
            uint64                 _objectID{ 0 };
            uint64                 _componentID{ 0 };
            EditorComponentIconRow _row{};      ///< 값으로 보관한다 — `findRow` 는 값을 돌려주므로 그 주소는 모으기가 끝나면 무효다
            float3                 _position{}; ///< 배지 가운데(월드)
            string                 _name;       ///< 오브젝트 이름(셀프테스트 마크 `viewport.billboard.<이름>`)
        };

        /**
         * @struct RetainedShapes
         * @brief 한 박자 늦어도 되는 시각화 하나가 지난번에 모은 선 · 글자와, 다시 모으는 창 예산입니다(`EditorVisualizerDrawList::tryReuseGathered`).
         * @details 배지(`_listBillboard`)는 간직하지 않는다 — 클릭 선택이 그 프레임에 그은 자리로 집는다.
         */
        struct SW_EDITOR_API RetainedShapes
        {
            /** @brief 모으기 함수입니다(`EditorVisualizerRegistration::GatherFunction` 과 같은 꼴). */
            using GatherFunction = void ( * )( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList );

            ENUM()
            enum class State : uint8
            {
                Empty = 0, ///< 간직한 것이 없다(다시 쓰기를 청하지 않는 시각화는 늘 이 상태다)
                Gathering, ///< 다시 쓰기를 청했고 이번에 새로 모으는 중이다 — 모으기가 끝나면 그 구간을 간직한다
                Retained   ///< 지난번에 모은 도형을 간직하고 있다
            };

            vector<EditorVisualizerLine> _listLine;
            vector<Text>                 _listText;
            EditorRefreshBudget          _refreshBudget;
            GatherFunction               _pGather;         ///< 이 칸의 모으기 함수. 등록 줄이 바뀌면(확장 다시 읽기) 칸을 새로 만든다
            uint64                       _inputDigest;     ///< 모을 때의 입력 요약 — 달라지면 예산과 무관하게 다시 모은다
            size_t                       _gatherLineBegin; ///< `Gathering`: 이 시각화의 첫 선 자리
            size_t                       _gatherTextBegin; ///< `Gathering`: 이 시각화의 첫 글자 자리
            State                        _state;

            RetainedShapes( ClockReference clock, GatherFunction pGather );
        };

        /** @brief 꺾은선이 선분을 내는 가장 적은 점 수입니다. */
        static constexpr uint32 kMinLoopPointCount = 2;
        /**
         * @brief 선택한 오브젝트마다 선 도형(선택 상자 · 선언형 모양)을 내는 상한입니다. 그 뒤의 선택은 선택 상자를 감싸는 상자 하나로 그리고 선언형 모양은 그리지 않습니다.
         * @details shortcut: CPU 선분은 선택 수에 비례해 8000 개 선택이면 선택 상자만 96,000 개다. 선택 전부의 윤곽이 필요해지면 상용 엔진처럼 GPU 외곽선 패스로 바꾼다.
         */
        static constexpr uint32 kMaxDrawnSelectionCount = 256;

        vector<EditorVisualizerLine> _listLine;
        vector<Text>                 _listText;
        vector<Billboard>            _listBillboard;
        vector<uint32>               _listGatheredLineCount; ///< 등록 순서마다 이번 프레임에 모은 선분 수(끈 것은 0) — 감시 값 `Editor.VisualizerSegments`
        bool                         _bDebugDrawGathered{ false };
        vector<RetainedShapes>       _listRetained;                        ///< 등록 순서마다 간직한 도형(프레임 사이에 남는다 — `clear` 가 지우지 않는다)
        RetainedShapes*              _pGatheringRetained{ nullptr };       ///< `gatherOne` 이 모으기 함수를 부르는 동안의 그 칸
        ClockReference               _clock{ ClockReference::realTime() }; ///< 다시 모으는 창을 재는 시계(테스트가 손 시계로 바꾼다)

        /** @brief 선분 하나를 더합니다. */
        void addLine( const EditorVisualizerLine& line ) { _listLine.push_back( line ); }
        /** @brief 상자의 12 모서리를 선분으로 더합니다. @p prototype 의 색 · 굵기 · 역할 · 통계를 모든 모서리에 쓴다. */
        void addBox( const AABB& box, const EditorVisualizerLine& prototype );
        /** @brief 닫힌 꺾은선(마지막 점에서 첫 점으로 잇는다)을 더합니다. */
        void addLoop( const float3* pArrPoint, uint32 pointCount, const EditorVisualizerLine& prototype );
        /**
         * @brief 골격 · AI 같은 대상별 디버그 그림이 @p object 를 그릴지입니다. 숨긴 오브젝트는 빼고, "선택만"(`args._bSelectedOnly`)이면 선택한 것만 남깁니다.
         * @param pLogicOwner 그림을 내는 쪽이 따로 있으면(AI 조종자 오브젝트) 그것을 선택해도 그립니다.
         */
        static bool isDebugTarget( const EditorViewportVisualizerArgs& args, const GameObject& object, const GameObject* pLogicOwner = nullptr );
        /** @brief 비운 뒤 켜진 시각화의 모으기 함수(`EditorVisualizerRegistration::_pGather`)를 차례로 불러 채웁니다(메인 스레드, 씬을 읽는다). */
        void gatherAll( const EditorViewportVisualizerArgs& args, const EditorVisualizerToggles& toggles );
        /**
         * @brief 한 박자 늦어도 되는 시각화의 모으기 함수가 첫머리에 부릅니다. 지난번에 모은 선 · 글자를 다시 써도 되면 그것을 싣고 true 를 돌려주니, 함수는 모으지 않고 돌아갑니다.
         * @param inputDigest 바뀌면 바로 다시 모아야 하는 입력(씬 · 설정)의 요약입니다. 같을 때만 다시 씁니다.
         * @details 다시 쓰는 때는 입력이 그대로이고 이 시각화의 창 예산(`EditorRefreshBudget`)이 찬 동안이다. 가벼운 모으기는 예산 안이라 매 프레임 새로 모으고, 무거운 것만 창마다 한 번으로 준다.
         *          결정적 실행은 예산이 무제한이라 늘 새로 모은다. 움직이는 상태(물리 · 골격 · AI · 디버그 큐)를 보여 주는 시각화는 부르지 않는다 — 늦은 그림이 결함으로 읽힌다.
         *          `gatherOne` 밖에서(모으기 함수를 바로 부른 테스트) 부르면 간직할 칸이 없어 늘 false 다.
         */
        [[nodiscard]] bool tryReuseGathered( uint64 inputDigest );

    private:
        /** @brief 목록을 비웁니다(용량은 남긴다). */
        FUNCTION( TestCallable )
        void clear();
        /** @brief 등록 순서 @p slot 의 모으기 함수 @p pGather 를 한 번 부릅니다(`gatherAll` 의 한 걸음). 함수가 다시 쓰기를 청했으면(`tryReuseGathered`) 새로 모은 구간을 그 칸에 간직합니다. */
        FUNCTION( TestCallable )
        void gatherOne( uint32 slot, RetainedShapes::GatherFunction pGather, const EditorViewportVisualizerArgs& args );
    };

    /**
     * @class EditorVisualizerLineSink
     * @brief 물리 · 내비메시의 디버그 선 출구(`IPhysicsDebugRenderer`)를 도형 목록으로 받습니다. 엔진은 그리는 쪽을 모르므로 선 값만 넘긴다.
     */
    class SW_EDITOR_API EditorVisualizerLineSink final : public IPhysicsDebugRenderer
    {
    public:
        EditorVisualizerLineSink( EditorVisualizerDrawList& drawList, EditorVisualizerStatSlot statSlot )
            : _drawList{ drawList }
            , _statSlot{ statSlot }
        {
        }

        void drawLine( const float3& from, const float3& to, const float4& color ) override;

    private:
        EditorVisualizerDrawList& _drawList;
        EditorVisualizerStatSlot  _statSlot;
    };
} // namespace sw::editor
