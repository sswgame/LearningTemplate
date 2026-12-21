/**
 * @file MeshModifierEditorSubsystem.h
 * @brief 메시 모디파이어 편집 세션 — 대상 메시 오브젝트, 스택, 되돌리기, 미리보기 정점, 사이드카 저장, 베이크를 한 곳에 둡니다(ImGui 를 모릅니다).
 * @details 이 확장이 기여하는 에디터 서브시스템이다(`SW_EDITOR_SUBSYSTEM`). 패널과 시각화가 `editor::findSubsystem<MeshModifierEditorSubsystem>()` 로 같이 본다.
 *          씬에는 아무것도 붙이지 않는다 — 스택은 메시 옆 사이드카 문서(`<메시>.modifiers.json`)에, 결과는 베이크로 새 `.mesh` 에셋이 된다.
 *          그래서 확장 모듈이 없는 런타임(게임 · Shipping)에서도 씬과 에셋이 그대로 읽힌다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/Workspace/Selection/ListSelection.h"
#include "Editor/Common/Workspace/Undo/EditSnapshotHistory.h"

#include "Engine/Graphics/Mesh/MeshAssetFormat.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierStack.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierTextureSampler.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw::editor
{
    class AssetWriter;
} // namespace sw::editor

namespace sw
{
    class GameObject;
    class Mesh;
    class MeshComponent;
} // namespace sw

namespace sw::editor
{
    class EditorDocument;

    /**
     * @class MeshModifierEditorSubsystem
     * @brief 대상 하나의 모디파이어 편집 상태입니다. 바깥 입력(스플라인 · 다른 메시 · 오브젝트 변환)도 이 세션이 씬에서 읽어 줍니다.
     */
    class MeshModifierEditorSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "MeshModifierEditorSubsystem" );

        /** @brief 미리보기 선을 그릴 최대 삼각형 수입니다. 넘으면 고르게 건너뜁니다. */
        static constexpr size_t kMaxPreviewTriangleCount = 20000;
        /** @brief 미리보기 시간 칸의 상한(초)입니다. 재생은 여기서 0 으로 되감습니다. */
        static constexpr Duration kMaxPreviewTimeSeconds = Duration::fromSeconds( 600 );

        MeshModifierEditorSubsystem();
        ~MeshModifierEditorSubsystem() override;

        /** @brief 에디터 범위에 걸린 세션입니다. 프레임 앞 sync 전이면 nullptr 입니다. 패널 View 가 작업 공간 헤더(`EditorService.h`) 없이 찾는 창구다(`docs/agents/EditorUI.md` MVVM). */
        [[nodiscard]] static MeshModifierEditorSubsystem* find();
        /** @brief 메인 씬에서 선택한 오브젝트를 대상으로 둡니다(`setTarget` — 모델링 도구는 레벨의 오브젝트를 고친다, 언리얼 Modeling Mode 는 레벨 선택). */
        [[nodiscard]] expected<void> setTargetFromSelection();
        /**
         * @brief 참조 매개변수가 고를 수 있는 오브젝트 이름을 @p outListName 에 채웁니다(먼저 비운다). 참조는 이름으로 찾으므로 이름 없는 오브젝트는 뺀다.
         * @param pRequiredComponentHint 걸러 볼 컴포넌트입니다. 그것을 가진 오브젝트가 하나도 없으면 @p outAnyMatch 가 false 이고 전체를 담는다.
         */
        void collectReferenceCandidates( const utf8* pRequiredComponentHint, vector<string>& outListName, bool& outAnyMatch ) const;
        /** @brief 메인 씬에서 선택한 오브젝트의 이름을 @p outName 에 씁니다. 없거나 @p pRequiredComponentHint 컴포넌트가 없으면 경고를 남기고 false 입니다. */
        [[nodiscard]] bool tryPickSelectedReference( const utf8* pRequiredComponentHint, string& outName ) const;

        /** @brief 대상 메시 컴포넌트에 걸어 둔 미리보기 메시를 원래 메시로 되돌립니다(모듈이 내려가도 씬에 미리보기가 남지 않게). */
        void shutdownSubsystem() override;

        /**
         * @brief 대상을 바꿉니다. 메시 컴포넌트의 `.mesh` 를 읽고, 사이드카가 있으면 스택을 읽습니다.
         * @details 저장하지 않은 스택이 있으면 `AlreadyExists` 로 거절하고 지금 대상 · 스택 · 기록을 그대로 둔다 — 보호가 패널 버튼에만 있으면 다른 호출 길(자동화 · 단축키)이
         *          편집을 조용히 지운다(감사 G-12, 언리얼 에셋 에디터가 닫기 전에 저장을 묻는 자리를 세션이 쥔다). 읽지 못하면 다른 오류이고 대상은 비운다.
         *          내장 도형("Cube" 등)은 `.mesh` 가 아니라 대상이 될 수 없다.
         */
        [[nodiscard]] expected<void> setTarget( GameObject* pObject );
        /**
         * @brief 이미 읽은 메시 데이터 @p sourceData 로 대상을 바꿉니다(`setTarget` 의 읽은 뒤 몫). 절차 메시로 세션을 시험할 때도 쓴다.
         * @details 저장하지 않은 스택이 있으면 `setTarget` 과 같이 거절한다. @p meshPath 곁의 사이드카가 있으면 스택을 읽고, 읽지 못하면 대상을 비우고 오류다(`loadSidecar`).
         */
        [[nodiscard]] expected<void> setTargetData( GameObjectHandle target, string_view meshPath, MeshAssetData sourceData );
        void                         clearTarget();
        /** @brief 새 에디터 프로세스처럼 비웁니다 — 대상 · 저장하지 않은 스택 · 되돌리기 이력. 앞 단계가 남긴 저장하지 않은 스택은 `Use Selection` 을 막는다. */
        void resetToFreshEditor() override;
        /** @brief 대상 오브젝트입니다. 지워졌으면 nullptr 입니다. */
        GameObject* findTarget() const;
        bool        hasTarget() const { return _meshPath.empty() == false; }

        /** @brief 세션의 문서입니다(되돌리기 스택 · 사이드카 디스크 기준). 패널보다 오래 살아 패널이 이것을 자기 문서로 쓴다(`MeshModifiersPanel::getEditorDocument`). */
        EditorDocument& getDocument() { return *_pDocument; }
        /** @brief 되돌리기 명령이 쌓이는 스택입니다(`getDocument`). 되돌리기 · 다시 하기는 이 스택에만 있다(패널은 `undoDocument`). */
        CommandStack& getUndoStack();

        /** @brief 되돌리기 · 다시 하기가 스택 글을 넣습니다. 읽지 못하면 앞 스택 그대로이고 false 입니다. */
        [[nodiscard]] bool applyStackText( const string& text );
        /** @brief 스택이 바뀌었다고 알립니다. 다음 `refreshPreview` 가 다시 겁니다. */
        void markDirty() { _bPreviewDirty = SW_TRUE; }
        /**
         * @brief 편집 @p edit 를 되돌리기 한 단계로 감싸고 미리보기를 다시 걸게 합니다. 스택을 바꾸는 길은 이것뿐이다(전 값은 창구가 @p edit 앞에서 잡는다).
         * @details 위젯 · 손잡이를 끄는 동안(`bindWidgetInteraction` · 손잡이 끌기)의 편집은 구간 하나라 놓은 뒤 `flushEdit` 가 한 단계로 올린다.
         */
        template <typename TEdit>
        void applyEdit( TEdit&& edit )
        {
            runEdit( SW_DELEGATE_LAMBDA( Delegate<void()>, [&edit]()
            { edit(); } ) );
        }
        /** @brief 패널 위젯을 끄는 중인지 읽는 법 @p readInteraction 을 겁니다(패널은 `EditorWidgets::getEditInteraction`). 세션은 ImGui 를 모른다. */
        void bindWidgetInteraction( Delegate<EditInteraction()> readInteraction ) { _readWidgetInteraction = std::move( readInteraction ); }
        /** @brief 쥔 끄는 구간이 있고 위젯 · 손잡이를 놓았으면 한 단계로 올립니다. 패널과 화면 도구가 프레임마다 부른다. */
        void flushEdit() { _history.flush(); }
        /**
         * @brief 바뀌었으면 원본 정점에 스택을 다시 겁니다(CPU 기준 경로). GPU 미리보기가 켜져 있으면 같은 적용에서 모은 입력 상자로 변형 프로그램도 다시 겁니다.
         * @details 고른 모디파이어 앞까지 건 결과(앞부분 캐시)를 들고, 앞부분 모디파이어의 저장 글 · 시간 · 메시 변환이 그대로면 고른 것부터만 다시 건다.
         *          앞부분이 읽는 씬 입력(참조 오브젝트 변환 · 곡선 · 텍스처 파일)은 캐시를 만들 때의 값이다 — 앞부분이나 고른 번호가 바뀌면 다시 읽는다.
         */
        void refreshPreview();

        /**
         * @brief 셰이딩 미리보기 — 대상 메시 컴포넌트에 스택 결과 메시를 바꿔 끼워 뷰포트가 셰이딩된 결과를 그리게 합니다.
         * @details 켜진 모디파이어가 모두 GPU 표에 있으면(`MeshModifierGPUProgram::canMake`) 레스트 정점 + GPU 모프 + 변형 프로그램으로 그린다.
         *          매개변수만 바뀌면 프로그램만 다시 건다(정점 버퍼를 다시 만들지 않는다). 아니면 CPU 결과 정점을 올린 메시를 바뀔 때마다 새로 끼운다.
         *          메시 컴포넌트의 런타임 지정(`setMesh`)이라 저장되지 않는다. 끄면 원래 메시와 와이어 미리보기만 남는다. 기본은 켬이다.
         */
        void setShadedPreviewEnabled( bool bEnabled );
        bool isShadedPreviewEnabled() const { return _bShadedPreview; }
        /** @brief GPU 변형 프로그램 미리보기가 지금 대상에 걸려 있으면 true 입니다(CPU 결과 메시가 걸려 있으면 false). */
        bool isGPUPreviewActive() const { return _originalMesh != nullptr && _gpuPreviewMesh != nullptr && _cpuPreviewMesh == nullptr; }
        /** @brief GPU 로 못 옮긴 첫 모디파이어 번호입니다(-1 이면 막는 모디파이어가 없거나 스택 설정이 막는다). 패널 안내에 씁니다. */
        int32 getGPUPreviewBlockingIndex() const { return _gpuBlockingIndex; }
        /** @brief 미리보기 결과의 월드 선분(삼각형 변)입니다(점 둘씩). 세션이 쥔 목록이라 다음 호출 전까지만 유효하고, 결과 · 메시 변환이 바뀔 때만 다시 만든다. */
        const vector<float3>& acquirePreviewSegments();
        /** @brief 메시 로컬 → 월드 행렬입니다(대상이 없으면 단위 행렬). */
        float4x4 computeMeshToWorld() const;
        /** @brief 원본 메시의 로컬 경계 상자입니다. */
        const AABB& getSourceBounds() const { return _sourceBounds; }

        /** @brief 스택을 사이드카 문서에 씁니다. 성공하면 지금 스택이 저장된 상태가 됩니다(`isStackUnsaved`). */
        [[nodiscard]] bool saveSidecar( AssetWriter& writer );
        /** @brief `saveSidecar` 가 쓸 사이드카의 디스크 경로입니다(메시 파일 곁). 대상이 없거나 메시 자리를 풀지 못하면 빈 값입니다(이유는 `toDiskPath` 가 남긴다). */
        [[nodiscard]] optional<DiskPath> findSidecarPath() const;
        /**
         * @brief 사이드카 문서에서 스택을 다시 읽습니다. 읽으면 true 이고 그 스택이 저장된 상태가 됩니다. 문서가 없으면 false 입니다.
         * @details 문서가 있는데 읽지 못하면 오류이고 스택과 쓰기 기준은 그대로다. 빈 스택을 저장된 상태로 두면 다음 저장이 그 문서를 말없이 덮었다(언리얼도 읽지 못한 패키지에는 저장하지 않는다).
         */
        [[nodiscard]] expected<bool> loadSidecar();
        /** @brief `loadSidecar` 를 되돌리기 한 단계로 합니다(Reload). 읽으면 그 단계가 저장 지점이다. */
        [[nodiscard]] bool reloadSidecar();
        /**
         * @brief 스택이 마지막으로 읽거나 쓴 사이드카(없었으면 빈 스택)에서 바뀌었으면 true 입니다. 패널의 미저장 표시 · 닫기 확인이 이 값을 본다.
         * @details 문서 스택의 판 번호가 저장 지점과 다른지로 본다(`EditorDocument::isUnsaved`). 되돌리기로 저장한 판에 돌아오면 다시 false 다. 대상이 없으면 false 이고,
         *          읽을 때 저장 글을 만들지 못했으면 true 다. 그리기마다 물어도 직렬화하지 않는다(감사 E-9).
         */
        bool isStackUnsaved() const;
        /** @brief 저장하면 사이드카에 쓸 글입니다(자동 저장 사본). 대상이 없으면 오류입니다. */
        [[nodiscard]] expected<string> tryMakeSidecarText() const;
        /** @brief 사이드카 사본 글 @p text 를 저장하지 않은 스택으로 입힙니다(되돌리기 기록에 남긴다). 대상이 없거나 읽지 못하면 false 이고 스택은 그대로입니다. */
        [[nodiscard]] bool restoreSidecarText( string_view text );
        /** @brief "Don't Save" — 스택을 마지막으로 읽거나 쓴 상태로 돌립니다(되돌리기 기록에 남긴다). 대상이 없으면 아무것도 하지 않습니다. */
        void revertStackToSaved();
        /**
         * @brief 스택을 건 결과를 새 메시 에셋(`<메시>_modified.mesh`)으로 씁니다. 원본은 덮어쓰지 않습니다.
         * @details 스킨 가중치는 정점 수가 같아 그대로 옮긴다. 모프 타깃은 위치가 바뀌어 차이가 맞지 않으므로 버리고 경고한다.
         * @param pOutPath 쓴 에셋 id 를 받습니다(선택).
         */
        [[nodiscard]] bool bake( string* pOutPath ) const;

        MeshModifierStack&       getStack() { return _stack; }
        const MeshModifierStack& getStack() const { return _stack; }
        const string&            getMeshPath() const { return _meshPath; }
        int32                    getSelectedIndex() const { return _selectedIndex.get(); }
        void                     setSelectedIndex( int32 index ) { _selectedIndex.select( index ); }
        float32                  getPreviewTime() const { return _previewTime; }
        void                     setPreviewTime( float32 time );
        /** @brief 미리보기 시간을 재생하는지입니다. 켜면 `advancePreviewTime` 이 시간을 흘려 애니메이션 모디파이어가 움직입니다. */
        bool isPreviewPlaying() const { return _bPreviewPlaying; }
        void setPreviewPlaying( bool bPlaying ) { _bPreviewPlaying = bPlaying; }
        /** @brief 재생 중이면 미리보기 시간을 @p deltaSeconds 만큼 흘립니다(패널이 프레임마다 부릅니다). */
        void advancePreviewTime( float32 deltaSeconds );

        /**
         * @brief 고른 모디파이어까지만 건 결과의 월드 선분입니다(점 둘씩, 변형 영향 미리보기). 세션이 쥔 목록이라 다음 호출 전까지만 유효합니다.
         * @details 고른 모디파이어가 없거나 마지막이면 비웁니다 — 전체 결과(`acquirePreviewSegments`)와 같기 때문이다. 결과는 스택 · 고른 번호 · 메시 변환이 바뀔 때만 다시 만든다.
         */
        const vector<float3>& acquireStagePreviewSegments();
        /**
         * @brief 고른 모디파이어의 입력 메시(앞선 켜진 모디파이어까지 건 결과)의 로컬 경계 상자입니다. 범위 · 격자 상자를 그릴 때 씁니다.
         * @details 고른 것이 없거나 첫 모디파이어면, 또는 결과가 무효면 원본 상자입니다. 스택이나 고른 번호가 바뀔 때만 다시 계산하고,
         *          단계 미리보기 캐시가 바로 앞까지의 결과면 그것을 재사용한다.
         */
        const AABB& getSelectedModifierInputBounds();

        /**
         * @brief 뷰포트와 패널이 함께 보는 격자 제어점 번호입니다. 고른 점이 없으면 -1 입니다(패널은 읽기만 하고 범위는 그리는 쪽이 자릅니다).
         * @details 점은 고를 때의 모디파이어(`_pointOwnerID`)의 것이다. 고른 번호에 다른 모디파이어가 있으면(다르게 고름 · 지우기 · 옮기기 · 되돌리기) -1 이다.
         */
        int32 getSelectedControlPoint() const;
        void  setSelectedControlPoint( int32 index );
        /** @brief 제어점을 옮길 때 대칭 짝도 함께 옮기는지입니다(패널의 Mirror 체크와 뷰포트 끌기가 같이 씁니다). */
        bool isMirrorEditing() const { return _bMirrorEditing; }
        void setMirrorEditing( bool bMirrorEditing ) { _bMirrorEditing = bMirrorEditing; }
        /** @brief 대칭 축 성분 번호(0 = X, 1 = Y, 2 = Z)입니다. */
        uint32 getMirrorAxis() const { return _mirrorAxis; }
        void   setMirrorAxis( uint32 axisIndex ) { _mirrorAxis = axisIndex <= 2u ? axisIndex : 0u; }

        // 바깥 입력 — 모디파이어 평가에는 `getModifierInputs` 가 이 함수들로 넘긴다
        [[nodiscard]] bool tryGetWorldMatrix( string_view reference, float4x4& outMatrix ) const;
        [[nodiscard]] bool tryGetCurveLength( string_view reference, float32& outLength ) const;
        [[nodiscard]] bool trySampleCurve( string_view reference, float32 fraction, float3& outPosition, float3& outTangent ) const;
        [[nodiscard]] bool tryGetMeshTriangles( string_view reference, vector<float3>& outListPosition ) const;
        [[nodiscard]] bool trySampleTexture( string_view assetPath, const float2& uv, float4& outColor ) const;
        /** @brief 모디파이어 평가(`MeshModifierEvaluation::_pInputs`)에 넘기는 바깥 입력 창구입니다. 이 세션과 수명이 같습니다. */
        const IMeshModifierInputs& getModifierInputs() const { return _modifierInputs; }

    private:
        /** @brief 세션의 바깥 입력 함수를 모디파이어의 입력 창구로 내보입니다. 세션이 멤버로 들어 수명이 같다. */
        class ModifierInputs final : public IMeshModifierInputs
        {
        public:
            explicit ModifierInputs( const MeshModifierEditorSubsystem& session )
                : _session{ session }
            {
            }

            [[nodiscard]] bool tryGetWorldMatrix( string_view reference, float4x4& outMatrix ) const override { return _session.tryGetWorldMatrix( reference, outMatrix ); }
            [[nodiscard]] bool tryGetCurveLength( string_view reference, float32& outLength ) const override { return _session.tryGetCurveLength( reference, outLength ); }
            [[nodiscard]] bool trySampleCurve( string_view reference, float32 fraction, float3& outPosition, float3& outTangent ) const override
            {
                return _session.trySampleCurve( reference, fraction, outPosition, outTangent );
            }
            [[nodiscard]] bool tryGetMeshTriangles( string_view reference, vector<float3>& outListPosition ) const override
            {
                return _session.tryGetMeshTriangles( reference, outListPosition );
            }
            [[nodiscard]] bool trySampleTexture( string_view assetPath, const float2& uv, float4& outColor ) const override { return _session.trySampleTexture( assetPath, uv, outColor ); }

        private:
            const MeshModifierEditorSubsystem& _session;
        };

        /** @brief `applyEdit` 의 몸통입니다 — 창구(`EditSnapshotHistory::getEditRecorder`)가 @p edit 앞에서 스택 글을 잡는다. 창구 헤더는 .cpp 만 본다. */
        void runEdit( const Delegate<void()>& edit );
        /** @brief 창구가 끄는 구간을 쥘지 정할 때 읽습니다 — 손잡이를 끄는 중이거나 패널 위젯이 활성이면 Continuous 다. */
        EditInteraction readEditInteraction() const;
        void            makeSourceMesh( MeshModifierMesh& outMesh ) const;
        /** @brief 미리보기 평가(메시 변환 · 씬 입력 · 시간 · 스택 입력 위치)를 만듭니다. */
        MeshModifierEvaluation makeEvaluation() const;
        /**
         * @brief 앞부분 캐시(`_prefixMesh` = 고른 모디파이어 앞까지 건 결과)를 맞춥니다.
         * @param bStackChanged 스택 · 시간이 바뀌었을 수 있으면 true(앞부분 저장 글을 비교한다). false 면 고른 번호가 바뀌었을 때만 비교한다.
         */
        void        updatePrefixCache( const MeshModifierEvaluation& evaluation, bool bStackChanged );
        static void makeSegments( const MeshModifierMesh& mesh, const float4x4& meshToWorld, vector<float3>& outListSegmentPoint );
        /** @brief 방금 건 CPU 적용의 평가 · 입력 상자로 셰이딩 미리보기를 맞춥니다(GPU 로 못 옮기면 CPU 결과 메시를 끼운다). */
        void updateShadedPreview( const MeshModifierEvaluation& evaluation, const vector<AABB>& listInputBounds, const vector<vector<float32>>& listInputWeight );
        /** @brief 미리보기 메시 @p mesh 를 대상에 끼웁니다. 대상에 우리 것이 아닌 메시가 걸려 있으면 그것을 원래 메시로 잡아 둡니다. */
        void mountPreviewMesh( MeshComponent& meshComponent, const shared_ptr<Mesh>& mesh );
        /** @brief 대상에 끼워 둔 미리보기 메시를 원래 메시로 되돌립니다. 대상이 지워졌으면 잡아 둔 포인터만 놓습니다. */
        void restoreOriginalMesh();

    private:
        MeshModifierStack           _stack;
        shared_ptr<Mesh>            _gpuPreviewMesh;           ///< 레스트 정점 + GPU 모프(엔진이 만든 메시라 모듈이 내려가도 소멸 코드는 엔진에 있다)
        uint8                       _bGPUPreviewColored   : 1; ///< GPU 미리보기 메시의 정점 색을 Paint 결과로 덮었다(칠하는 스택이 아니게 되면 원본 색으로 되돌린다)
        uint8                       _bShadedPreview       : 1;
        uint8                       _bPreviewDirty        : 1;
        uint8                       _bStagePreviewDirty   : 1;
        uint8                       _bInputBoundsDirty    : 1;
        uint8                       _bPreviewSegmentDirty : 1; ///< `_previewMesh` 가 바뀌어 `_listPreviewSegment` 를 다시 만들어야 한다
        uint8                       _bStageSegmentDirty   : 1; ///< `_stagePreviewMesh` 가 바뀌어 `_listStageSegment` 를 다시 만들어야 한다
        uint8                       _bMirrorEditing       : 1;
        uint8                       _bPreviewPlaying      : 1;
        shared_ptr<Mesh>            _cpuPreviewMesh; ///< CPU 결과 정점(GPU 로 못 옮기는 스택일 때만 있다)
        shared_ptr<Mesh>            _originalMesh;   ///< 미리보기를 끼우기 전 대상 컴포넌트의 메시
        vector<float4>              _listGPUProgram;
        int32                       _gpuBlockingIndex;
        MeshModifierMesh            _previewMesh;
        MeshModifierMesh            _stagePreviewMesh;          ///< 고른 모디파이어까지만 건 결과(`makeStagePreviewSegments`)
        MeshModifierMesh            _prefixMesh;                ///< 고른 모디파이어 앞까지 건 결과(앞부분 캐시, `updatePrefixCache`)
        vector<AABB>                _listPrefixInputBounds;     ///< 앞부분을 거는 동안 모은 입력 상자(GPU 프로그램용)
        vector<vector<float32>>     _listPrefixInputWeight;     ///< 앞부분을 거는 동안 모은 모디파이어별 입력 가중치(GPU 프로그램의 정점별 세기 표)
        vector<float3>              _listPreviewSegment;        ///< `acquirePreviewSegments` 의 캐시(월드 선분 끝점)
        float4x4                    _previewSegmentMeshToWorld; ///< 위 캐시를 만든 메시 변환
        vector<float3>              _listStageSegment;          ///< `acquireStagePreviewSegments` 의 캐시
        float4x4                    _stageSegmentMeshToWorld;   ///< 위 캐시를 만든 메시 변환
        vector<AABB>                _listPreviewInputBounds;    ///< `refreshPreview` 가 앞부분 사본에 이어 모으는 입력 상자. 멤버라 갱신마다 저장 공간을 다시 쓴다
        vector<vector<float32>>     _listPreviewInputWeight;    ///< 위와 같은 입력 가중치(지역 사본이면 갱신마다 모디파이어 수 × 정점 수를 새로 할당한다)
        string                      _prefixKey;                 ///< 앞부분 모디파이어의 한 줄 저장 글(`MeshModifierStack::makePrefixJSONText`)
        float4x4                    _prefixMeshToWorld;         ///< 앞부분을 건 메시 변환
        float32                     _prefixTime;                ///< 앞부분을 건 미리보기 시간
        int32                       _prefixEnd;                 ///< 앞부분의 끝 번호(-1 이면 캐시 없음)
        MeshAssetData               _sourceData;
        vector<float3>              _listSourcePosition;    ///< 원본 정점 위치(스택 입력 위치 · 원본 상자)
        unique_ptr<EditorDocument>  _pDocument;             ///< 되돌리기 스택과 사이드카를 읽은(쓴) 때의 내용(밖에서 바뀐 사이드카를 말없이 덮지 않는다). 기록보다 먼저 선언해 나중에 사라진다. 패널 View 가 이 헤더를 보므로 앞 선언만 둔다
        EditSnapshotHistory<string> _history;               ///< 스택 글(JSON) 되돌리기. 명령은 `_pDocument` 의 스택에 쌓인다
        Delegate<EditInteraction()> _readWidgetInteraction; ///< `bindWidgetInteraction`. 비면 위젯은 끄지 않는 것으로 본다
        expected<string>            _savedStackText;        ///< 마지막으로 읽거나 쓴 사이드카의 스택 저장 글(`isStackUnsaved` 의 기준). 못 만들었으면 오류 값이다
        string                      _meshPath;
        AABB                        _sourceBounds;
        GameObjectHandle            _target;
        MeshModifierTextureSampler  _textureSampler; ///< 텍스처 모디파이어가 읽는 이미지 캐시(`trySampleTexture`). 세션이 소유해 에디터마다 따로이고 세션과 함께 사라진다
        ModifierInputs              _modifierInputs; ///< 모디파이어 평가에 넘기는 바깥 입력 창구(`getModifierInputs`)
        float32                     _previewTime;
        ListSelection               _selectedIndex;
        AABB                        _inputBounds;       ///< 고른 모디파이어의 입력 상자 캐시(`getSelectedModifierInputBounds`, 앞부분 캐시에서 센다)
        int32                       _stagePreviewIndex; ///< `_stagePreviewMesh` 를 만든 고른 번호(-1 이면 없음)
        ListSelection               _selectedControlPoint;
        IdentityToken               _pointOwnerID; ///< `_selectedControlPoint` 를 고를 때 고른 모디파이어의 인스턴스 토큰. 지운 뒤 같은 주소에 새 모디파이어가 나도, 다시 지은 스택이어도 갈린다
        uint32                      _mirrorAxis;
    };
} // namespace sw::editor
