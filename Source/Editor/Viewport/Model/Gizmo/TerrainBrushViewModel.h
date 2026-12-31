/**
 * @file TerrainBrushViewModel.h
 * @brief 지형 칠하기 도구의 Model 쪽입니다 — 커서 레이로 지형을 맞추고 브러시 원 값을 모으며, 도구(View)가 보낸 명령(붓질 시작 · 적용 · 끝, 크기 바꾸기, 저장)을 지형에 적용합니다. ImGui 를 모릅니다.
 * @details 드래그를 시작하면 그 지형의 높이(또는 스플랫 가중치 · 구멍) 전부를 한 번 복사해 두고, 프레임마다 사본에 브러시(`TerrainBrush`)를 적용해 바뀐 사각형만 지형에 쓴다.
 *          놓으면 드래그 전체가 닿은 사각형의 전 · 후 값만 담아 되돌리기 하나(`Sculpt Terrain` · `Paint Terrain` · `Paint Terrain Holes`)를 남긴다 — 언리얼 Landscape Mode 의 붓질 트랜잭션 자리.
 *          쓴 값은 에셋 파일에 들어가지 않는다. 저장 명령이 원래 경로에 쓴다. 도구는 모드 등록 줄(`SW_EDITOR_TOOL_MODE`)의 정적 함수라 상태는 `EditorViewportToolSubsystem` 이 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TerrainComponent;
    struct Ray;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    struct TerrainBrushParams;

    /** @brief 도구가 보내는 명령의 종류입니다. */
    ENUM()
    enum class TerrainBrushCommandType : uint8
    {
        Begin,  ///< `_hit` 아래 지형의 붓질을 시작한다(지형 값 전부를 사본으로 둔다)
        Apply,  ///< 붓질 중인 지형의 `_hit` 에 이번 프레임의 브러시를 적용한다(엔진 프레임 경과만큼)
        End,    ///< 붓질을 마친다 — 바뀐 것이 있으면 되돌리기 하나를 남긴다
        Resize, ///< 크기 바꾸기 대상을 `_resolution` 으로 다시 표본화한다(되돌리기 `Resize Terrain`)
        Save,   ///< 마지막으로 고친 지형의 높이장 · 스플랫을 원래 에셋 경로에 쓴다
    };

    /**
     * @class TerrainBrushViewModel
     * @brief 붓질 · 크기 바꾸기 · 저장의 적용과 기록입니다(메인 씬, 메인 스레드). `EditorViewportToolSubsystem` 이 하나 소유한다(`getTerrainBrush`).
     * @details 상태(붓질 사본 · 되돌리기 자료)는 모델 형식이라 pimpl 로 숨긴다 — ViewModel 헤더는 모델 헤더를 include 하지 않는다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API TerrainBrushViewModel
    {
    public:
        /** @brief 도구가 이번 프레임에 그릴 값입니다(`TerrainBrushViewModel::gather`). */
        struct DrawState
        {
            float3         _hit{};                  ///< 커서 레이가 지형에 닿은 점
            vector<float3> _listCircle;             ///< 브러시 반경 원(지형 높이를 따라 띄운 꺾은선, 월드)
            vector<float3> _listInnerCircle;        ///< 감쇠가 시작되는 안쪽 원(없으면 비었다)
            uint32         _currentResolution{ 0 }; ///< 크기 바꾸기 대상 지형의 해상도(대상이 없으면 0)
            uint32         _resizeResolution{ 0 };  ///< 설정 창이 고른 새 해상도
            bool           _bHit{ false };
            bool           _bEditable{ false };
            bool           _bStroking{ false };
            bool           _bStrokeTargetAlive{ false };
            bool           _bCanSave{ false };
            bool           _bUnsaved{ false };
        };

        /** @brief 씬의 폴리지 레이어 하나입니다(`TerrainBrushViewModel::collectFoliageLayers`) — 밀도 레이어를 칠하면 그 자리에 심기고 지우면 사라진다. */
        struct FoliageLayer
        {
            string           _label{};             ///< `<오브젝트> / <레이어>`
            optional<uint32> _densityLayerIndex{}; ///< 밀도를 정하는 지형 레이어. 비면 칠할 수 없다(규칙이 지형 레이어를 보지 않는다)
        };

        /** @brief 도구 명령 하나입니다(값만 든다). */
        struct Command
        {
            TerrainBrushCommandType _type{ TerrainBrushCommandType::End };
            float3                  _hit{};
            uint32                  _resolution{ 0 };
        };

        /** @brief 한 프레임의 붓질 입력입니다(`TerrainBrushViewModel::stepStroke`). */
        struct StrokeInput
        {
            float3 _hit{};
            bool   _bUsable{ false };
            bool   _bStroking{ false };
            bool   _bStillDown{ false };
            bool   _bHit{ false };
            bool   _bPressed{ false };
        };

        REFLECT_BODY( DevReflect );
        /** @brief 지형 칠하기 모드의 id 입니다(모드 등록 줄 · 명령 · 키 범위가 함께 쓴다). */
        static constexpr const utf8* kModeID = "viewport.mode.terrain";
        /** @brief 레이 원 하나를 이루는 선분 수입니다. */
        static constexpr uint32 kCircleSegment = 48;

        /** @brief 붓질 명령 순서를 정합니다 — 쓸 수 없으면 끝, 붓질 중이면 놓았을 때 끝 · 닿았으면 적용, 아니면 누름이 시작 + 적용이다(ImGui · 씬 없이 테스트한다). */
        static void stepStroke( const StrokeInput& input, vector<Command>& outListCommand );
        /**
         * @brief 활성 씬의 폴리지 레이어를 모읍니다(비우고 채운다). 폴리지 칠하기는 그 레이어의 밀도 지형 레이어를 칠하는 것이다 — 배치는 지형을 따라 다시 계산된다(`FoliageTerrainFollowerSubsystem`).
         * @details 인스턴스를 따로 찍어 저장하지 않는다 — 배치는 규칙에서 나온다(언리얼 Landscape Grass 가 레이어 가중치를 따르는 것과 같다).
         */
        static void collectFoliageLayers( vector<FoliageLayer>& outListLayer );

        TerrainBrushViewModel();
        ~TerrainBrushViewModel();
        TerrainBrushViewModel( const TerrainBrushViewModel& )            = delete;
        TerrainBrushViewModel& operator=( const TerrainBrushViewModel& ) = delete;

        /** @brief 커서 레이 @p pRay(캔버스 밖이면 nullptr)로 지형을 맞추고 브러시 원 · 설정 창 값을 모읍니다. 맞은 지형은 크기 바꾸기 대상의 다음 후보로 남긴다. */
        void gather( const Ray* pRay, DrawState& outState );
        /** @brief 명령들을 차례로 적용합니다. */
        void apply( const vector<Command>& listCommand );
        /** @brief 브러시 설정입니다(설정 창과 개발 명령 `terrain.brush` 가 고칩니다). */
        TerrainBrushParams& getParams();
        /** @brief 설정 창이 새 해상도를 골랐습니다. */
        void setResizeResolution( uint32 resolution );
        /** @brief 크기 바꾸기 대상이 받는 해상도(청크 칸의 배수 + 1)를 모읍니다. 대상이 없으면 비었다. */
        void collectUsableResolutions( vector<uint32>& outListResolution ) const;
        /** @brief 도구가 UI 프레임 @p uiFrame 에 돌았다고 적습니다(감시 값 `Editor.TerrainBrushToolActive` — 프레임 번호는 View 가 준다). */
        void markActive( int32 uiFrame );
        /** @brief 도구가 마지막으로 돈 UI 프레임입니다. 돈 적이 없으면 비어 있다. */
        optional<int32> getLastActiveFrame() const;
        /** @brief 되돌리기 하나를 남기고 끝난 붓질 수입니다. */
        uint32 getStrokeCount() const;
        /** @brief 마지막 `gather` 의 커서 레이가 지형에 닿았는지입니다. */
        bool isCursorOnTerrain() const;
        /** @brief 크기 바꾸기 대상 지형(마지막으로 고친 것, 없으면 마지막으로 브러시가 닿은 것)의 높이장 해상도입니다. 대상이 없으면 0 입니다. */
        uint32 getResizeTargetResolution() const;
        /** @brief 크기 바꾸기 대상을 @p resolution 으로 다시 표본화하고 되돌리기 하나를 남깁니다(`terrain.resize`). 대상이 없거나 받지 않는 해상도면 false 입니다. */
        [[nodiscard]] bool resizeTarget( uint32 resolution );

    private:
        /** @brief 붓질 상태와 그 상태를 바꾸는 일입니다. 내용은 .cpp 에만 있다. */
        struct State;

        /** @brief 지형을 고쳐 저장할 것이 생겼다고 적습니다(되돌리기 · 다시 하기 단계가 부른다). */
        void markUnsaved();

        /**
         * @brief @p terrain 의 높이장과 가중치를 원래 에셋 경로에 씁니다. 지형이 읽은 뒤 밖에서 바뀐 파일이 있으면 알리고 아무것도 쓰지 않으며, 같은 @p writer 로 다시 저장하면 덮어쓴다.
         *        둘 중 하나라도 쓰지 못하면 둘 다 되돌린다(`EditorFileTransaction`).
         * @return 모두 썼으면 true 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool saveTerrain( AssetWriter& writer, TerrainComponent& terrain );

    private:
        unique_ptr<State> _pState;
    };
} // namespace sw::editor
