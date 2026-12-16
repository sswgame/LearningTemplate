/**
 * @file AudioGraphViewModel.h
 * @brief 소리 그래프 창의 모델 — 고치는 그래프 사본, 고른 노드, 다음 그리기에서 위치를 정할 새 노드, 잇기 · 넣기 · 지우기 · 옮기기 · 이름 바꾸기 · 출력 고르기,
 *        저장(검사 통과할 때만), 미리 듣기 재생 id. ImGui 를 모릅니다.
 * @details 캔버스와 속성 그리드는 같은 모델(`AudioGraphDef` 사본)을 고친다. 연결의 기준은 받는 노드의 입력 이름 목록(`_listInput`)이고, 캔버스의 링크는
 *          그 목록을 그린 것뿐이다 — 링크 표를 따로 두면 두 표가 어긋난다. 노드마다 나가는 핀 하나와(소스가 아니면) 들어오는 핀 하나가 있고,
 *          들어오는 핀은 링크를 여럿 받는다(입력의 합). 정적 함수는 ImGui 에 의존하지 않아 EditorTest 가 테스트한다.
 *          패널(`AudioGraphPanel`)은 캔버스(imgui-node-editor) · 속성 그리드를 그리고 캔버스가 낸 id 를 넘기기만 한다 — 계층 · 인스펙터 `Model/` 과 같은 선이다
 *          (언리얼 MetaSounds 의 문서 그래프와 Slate 그래프 패널이 나뉜 것과 같다). 연결 규칙은 이 클래스의 정적 함수(4절)이고, 캔버스 id 는 머티리얼 그래프와 같은 발급 표(`EditorGraphNodeIDTable`)가 든다.
 *          연 문서의 경로 · dirty · 되돌리기는 패널의 문서 기반(`EditorDocumentPanel`)이 든다 — 모델은 고친 일을 `takeEdit` 으로 넘길 뿐이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Widgets/Model/EditorNodeGraphRules.h"
#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Selection/ListSelection.h"

#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Graph/AudioGraphDef.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;
    /**
     * @struct AudioGraphEdit
     * @brief 모델이 사본을 고친 일 하나입니다. 그리기 끝에 모델이 그 이름으로 알린다(`publishEdit` — 끌기 한 번은 상호작용 구간이 한 단계로 묶는다).
     */
    struct AudioGraphEdit
    {
        const utf8* _pLabel{ nullptr }; ///< 되돌리기 이름. nullptr 이면 고친 것이 없다
    };

    /**
     * @class AudioGraphViewModel
     * @brief 소리 그래프 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class AudioGraphViewModel : public EditorDocumentModel<AudioGraphDef>
    {
    public:
        /** @brief 편집 알림 창구를 겁니다 — 문서 패널이 만들 때 한 번 건다(`EditorDocumentPanel::getDocumentEditRecorder`). 창구는 패널이 쥐어 이 모델보다 먼저 사라지지 않는다. */
        void registerDocumentEditRecorder( const DocumentEditRecorder& recorder ) { _pEditRecorder = &recorder; }
        /** @brief 옮긴 것으로 보는 위치 차이(캔버스 좌표)입니다. 부동소수 반올림을 고침으로 읽지 않는다. */
        static constexpr float32 kMoveEpsilon = 0.5f;

        AudioGraphViewModel();

        // ------------------------------------------------------------------------------
        // 1) 읽기 · 쓰기 · 되돌리기 · 미리 듣기
        // ------------------------------------------------------------------------------
        // 문서 읽기는 기반의 `loadDocument` 다. 에셋 id 를 사본으로 읽고, 위치가 없는 파일은 처음 배치를 한다. 없는 파일도 `Malformed` 다(새 그래프를 만드는 길이 없다).
        /** @brief 사본을 되돌리기 글(`captureText`)로 바꿉니다. 고른 노드 · 놓을 노드를 풉니다. 읽지 못하면 오류를 남기고 그래프 · 고름을 그대로 두며 false 입니다(이 모델이 쓴 글이라 결함이다). */
        [[nodiscard]] bool restore( string_view xmlText );
        /** @brief 되돌리기 · dirty 판정에 쓰는 사본의 글입니다. */
        string captureText() const { return _editGraph.saveToString(); }
        /** @brief 검사를 통과하면 @p diskPath 에 쓰고 true 입니다. 통과하지 못하면 쓰지 않고 오류를 남긴다(사본은 남아 계속 고칠 수 있다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer, const DiskPath& diskPath ) const;
        /** @brief 미리 듣기를 낼 오디오가 준비됐으면 true 입니다(에디터 오디오 서비스 — 창은 오디오를 직접 보지 않는다, MVVM 계약). */
        [[nodiscard]] static bool isPreviewAudioReady();
        /** @brief 저장된 @p path 의 파일을 2D 로 한 번 냅니다(버스 `ui`). 앞의 미리 듣기는 멈춘다. 오디오가 준비되지 않았으면 아무것도 하지 않는다. */
        void playPreview( const hashed_string& path );
        /** @brief 미리 듣기를 멈춥니다. */
        void stopPreview();
        /** @brief 미리 듣기가 끝났으면 재생 id 를 잊습니다(멈춤 단추가 끝난 소리를 가리키지 않는다). 그리기마다 부릅니다. */
        void refreshPreview();
        bool isPreviewPlaying() const { return _previewID.isValid(); }

        const AudioGraphDef& getGraph() const { return _editGraph; }
        /** @brief 속성 그리드가 바로 고치는 사본입니다. 고치면 `markEdited` 를 부릅니다. */
        AudioGraphDef& editGraph() { return _editGraph; }
        /** @brief 속성 그리드가 사본을 고쳤습니다. */
        void markEdited() { recordEdit( "Edit Audio Graph" ); }
        /** @brief 캔버스가 주석 상자를 고쳤습니다 — 종류에 맞는 되돌리기 이름으로 쌓는다. */
        void markCommentsEdited( EditorGraphCommentEdit edit );
        /**
         * @brief 이번 그리기에서 고친 일이 있으면 그 이름(모델이 정한다)으로 문서 편집을 알리고 비웁니다. 패널이 그리기 끝에 한 번 부른다.
         * @details 한 그리기 안의 여러 편집은 마지막 이름 하나로 넘긴다(되돌리기 한 단계). 알림 · 이름은 모델 안에서 끝난다(감사 E-16).
         */
        void publishEdit();

        // ------------------------------------------------------------------------------
        // 2) 캔버스 편집 — 캔버스가 낸 id 를 받는다
        // ------------------------------------------------------------------------------
        /**
         * @brief 캔버스 그리기를 시작한다 — 놓을 새 노드를 이번 프레임의 "놓는 중" 으로 옮깁니다(다음 프레임에는 없다).
         * @details 예전에는 놓을 노드를 노드를 그리면서 지워, 같은 프레임 뒤의 옮김 판정이 그 노드를 건너뛰는 조건이 늘 거짓이었다.
         */
        void beginCanvasFrame();
        /** @brief 이번 프레임에 데이터 위치를 캔버스에 넣을 노드면 true 입니다(새로 넣은 노드). */
        bool isPlacingNode( uint32 nodeIndex ) const { return _placingNode >= 0 && static_cast<int32>( nodeIndex ) >= _placingNode; } ///< 새 노드는 늘 뒤에 붙는다 — 놓을 첫 번호부터 끝까지(복제는 여럿)
        /** @brief 핀 id 를 풉니다. 모르는 핀이면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, bool& outbInput ) const;
        /** @brief 출력 핀 @p fromPin 에서 입력 핀 @p toPin 으로 잇습니다. 규칙(소스 입력 · 겹침 · 고리)이 거절하면 false 입니다. */
        bool connectPins( uint32 fromPin, uint32 toPin );
        /** @brief 종류 @p type 의 노드를 캔버스 자리 @p canvasPosition 에 넣고 고릅니다. 다음 캔버스 프레임이 그 자리에 놓는다. */
        bool addNode( AudioGraphNodeKind type, const float2& canvasPosition );
        /**
         * @brief 캔버스 노드 id @p listNodeID 의 노드를 비켜 복제합니다(Ctrl+D · 붙여 넣기 — 정적 `duplicateNodes`). 한 편집으로 남기고 마지막 사본을 고릅니다.
         * @return 만든 노드 수입니다.
         */
        uint32 duplicateNodes( const vector<hashed_string>& listName, const float2& offset );
        /** @brief 캔버스 노드 id 를 노드 이름으로 바꿉니다(복사 버퍼는 이름을 둔다 — 지우면 번호가 당겨진다). 모르는 id 는 건너뜁니다. */
        void collectNodeNames( const vector<uint32>& listNodeID, vector<hashed_string>& outListName ) const;
        /** @brief 캔버스에서 지운 링크 · 노드를 지웁니다. 링크 먼저, 번호가 밀리지 않게 뒤 자리부터 지운다. 지운 노드가 있으면 고름 · 놓을 노드를 푼다. */
        void applyDeletions( vector<uint32>& inoutListLinkID, vector<uint32>& inoutListNodeID );
        /** @brief 캔버스의 노드 위치 @p position 을 데이터에 싣습니다(놓는 중인 노드는 건너뛴다). */
        void recordNodePosition( uint32 nodeIndex, const float2& position );
        /** @brief 캔버스에서 고른 노드 id 를 고른 노드로 둡니다. */
        void selectNodeByID( uint32 nodeID );

        // ------------------------------------------------------------------------------
        // 3) 인스펙터
        // ------------------------------------------------------------------------------
        /** @brief 고른 노드입니다. 없으면 nullptr 입니다(그리드가 바로 고친다). */
        [[nodiscard]] AudioGraphNodeDef* editSelectedNode();
        /** @brief 고른 노드를 그래프 출력으로 둡니다. */
        void setSelectedAsOutput();
        /** @brief 고른 노드 이름이 @p previousName 에서 바뀌었으면 다른 노드의 입력 · 그래프 출력도 따라가게 합니다(이름이 연결의 기준이다). */
        void followSelectedRename( const hashed_string& previousName );
        /** @brief 처리 순서(노드 번호)를 다시 셉니다. 링크가 깨졌으면 false 입니다. */
        [[nodiscard]] bool    refreshProcessingOrder() { return _editGraph.makeProcessingOrder( _listOrder ); }
        const vector<uint32>& getProcessingOrder() const { return _listOrder; }

        // ------------------------------------------------------------------------------
        // 4) 캔버스 편집 판단 — 노드 · 핀 · 연결 id, 잇기 · 노드 넣기 · 복제(그래프 값만 고친다, 실패한 변경은 모델을 바꾸지 않는다)
        // ------------------------------------------------------------------------------
        /** @brief 노드 @p nodeIndex 의 캔버스 id 입니다. 노드가 있는 동안 바뀌지 않는다(`EditorGraphNodeIDTable` — 머티리얼 그래프와 같은 표). */
        [[nodiscard]] uint32 makeNodeID( uint32 nodeIndex ) const { return _nodeIDs.getID( nodeIndex ); }
        /** @brief 노드의 나가는 핀 id 입니다. */
        [[nodiscard]] uint32 makeOutputPinID( uint32 nodeIndex ) const { return makeNodeID( nodeIndex ) * kPinScale; }
        /** @brief 노드의 들어오는 핀 id 입니다. */
        [[nodiscard]] uint32 makeInputPinID( uint32 nodeIndex ) const { return makeNodeID( nodeIndex ) * kPinScale + 1; }
        /** @brief 받는 노드 @p readerIndex 의 입력 자리 @p inputSlot 을 그린 링크 id 입니다. */
        [[nodiscard]] uint32 makeLinkID( uint32 readerIndex, uint32 inputSlot ) const { return makeNodeID( readerIndex ) * kLinkScale + inputSlot; }
        /** @brief 캔버스 노드 id 의 노드 번호입니다. 지금 사본에 없는 id 면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findNodeIndexByID( uint32 nodeID ) const { return _nodeIDs.findIndex( nodeID ); }

        /**
         * @brief 노드 @p fromIndex 의 출력을 노드 @p toIndex 의 입력에 잇습니다(받는 쪽 `_listInput` 끝에 이름을 더한다).
         * @return 받는 쪽이 소스 · 자기 자신 · 이미 이은 노드이거나 고리가 생기면 false 이고 모델은 그대로입니다.
         */
        [[nodiscard]] static bool connect( AudioGraphDef& inoutDef, uint32 fromIndex, uint32 toIndex );

        /**
         * @brief 종류 @p type 의 노드를 @p canvasPosition 에 넣고 번호를 돌려줍니다. 이름은 종류 이름 + 겹치지 않는 번호입니다(`Sine2`).
         * @return 노드 수 상한이면 false 이고 모델은 그대로입니다.
         */
        [[nodiscard]] static bool addNode( AudioGraphDef& inoutDef, AudioGraphNodeKind type, const float2& canvasPosition, uint32& outNodeIndex );
        /**
         * @brief 노드 @p listName 을 @p offset 만큼 비켜 복제합니다(언리얼 MetaSound · 그래프의 Duplicate). 값 · 클립은 같고 이름은 종류 이름 + 새 번호다.
         * @details 입력은 복제한 노드끼리의 것만 새 이름으로 잇는다(바깥 노드에서 오던 입력은 버린다 — 사본이 원본 신호를 몰래 더하지 않게). 노드 수 상한이면 거기서 멈춘다.
         * @return 새 노드의 이름입니다(원본 순서).
         */
        static vector<hashed_string> duplicateNodes( AudioGraphDef& inoutDef, const vector<hashed_string>& listName, const float2& offset );
        /**
         * @brief 노드 이름 @p listName 을 복사 버퍼 글로 씁니다. 이름마다 `<바이트 수>:<이름>` 이라 이름에 어떤 글자(`,` · 줄바꿈)가 있어도 다시 읽힌다.
         * @details 이름은 사용자가 그리드에서 고치는 글이다. 구분자로 이으면 그 글자가 든 이름이 둘로 쪼개져 엉뚱한 노드를 붙인다.
         */
        [[nodiscard]] static string writeNodeNames( const vector<hashed_string>& listName );
        /** @brief `writeNodeNames` 글을 이름 목록으로 읽습니다(비우고 채운다). 꼴이 틀리면 false 이고 @p outListName 은 빈다. */
        [[nodiscard]] static bool readNodeNames( string_view text, vector<hashed_string>& outListName );
        /** @brief 모든 노드의 위치가 원점이면(처음 여는 손으로 쓴 파일) 처리 깊이를 열, 같은 깊이의 순서를 행으로 놓습니다. 놓았으면 true 입니다. 같은 그래프는 늘 같은 자리에 놓는다. */
        static bool layoutIfUnplaced( AudioGraphDef& inoutDef );

    private:
        ToolAssetLoadResult readDocument( string_view path, AudioGraphDef& outStaged, string& outStatus ) const override;
        /** @brief 읽은 그래프를 사본으로 받고 고른 노드 · 놓을 노드 · 쌓인 편집을 비웁니다. */
        void applyDocument( string_view path, AudioGraphDef&& staged, ToolAssetLoadResult result ) noexcept override;
        /**
         * @brief 편집 알림 창구입니다 — 알리면 되돌리기 한 단계와 미저장이 된다(위젯이 활성인 동안은 상호작용 구간 하나). 창구를 걸지 않았으면 멈춘다.
         * @details 이 모델의 편집 연산만 쓴다(감사 E-16) — 무엇을 고쳤는지와 되돌리기 이름은 모델이 정하고, View 는 연산만 부른다.
         */
        const DocumentEditRecorder& getEditRecorder() const;
        /** @brief 고친 일을 쌓습니다. 한 그리기 안의 여러 편집은 마지막 이름 하나로 넘긴다(되돌리기 한 단계). */
        void recordEdit( const utf8* pLabel ) { _pendingEdit = AudioGraphEdit{ pLabel }; }
        /** @brief 노드 번호로 든 고름 · 놓을 노드를 풉니다(그래프를 통째로 바꾸거나 노드를 지웠을 때). */
        void clearNodeRefs();
        /** @brief 노드 목록이 바뀐 사본에 캔버스 id 를 다시 맞춥니다. 같은 이름의 노드는 옛 id 를 이어 받는다. 노드를 넣거나 지우거나 사본을 바꾼 뒤마다 부른다. */
        void rebuildNodeIDs();

        // 캔버스 편집 판단에 쓰는 칸 수 · 배치 간격
        /** @brief 노드 하나가 쓰는 핀 id 칸의 수입니다(나가는 핀 0, 들어오는 핀 1). */
        static constexpr uint32 kPinScale = 4;
        /** @brief 링크 id 에서 받는 노드 하나가 쓰는 칸의 수입니다(입력 목록의 자리). 노드 수 상한과 같다. */
        static constexpr uint32 kLinkScale = static_cast<uint32>( AudioGraphDef::kMaxNodeCount );
        /** @brief 처음 배치의 칸 간격(캔버스 좌표)입니다. */
        static constexpr float32 kLayoutColumnWidth = 240.0f;
        static constexpr float32 kLayoutRowHeight   = 130.0f;

        /** @brief 핀 id 의 노드 번호와 방향입니다. 모르는 핀이면 false 입니다(소스 노드의 들어오는 핀 포함). */
        [[nodiscard]] bool tryDecodePinID( uint32 pinID, uint32& outNodeIndex, bool& outbInput ) const;
        /** @brief 링크 id 의 받는 노드와 입력 자리입니다. 지금 모델에 없는 링크면 false 입니다. */
        [[nodiscard]] bool tryDecodeLinkID( uint32 linkID, uint32& outReaderIndex, uint32& outInputSlot ) const;

        /** @brief 받는 노드의 입력 자리 하나를 지웁니다. 자리가 없으면 false 입니다. */
        [[nodiscard]] static bool disconnect( AudioGraphDef& inoutDef, uint32 readerIndex, uint32 inputSlot );

        /** @brief 노드를 지우고 다른 노드의 입력에서 그 이름을 뺍니다. 출력 노드였으면 출력이 비어 검사가 저장을 막습니다(고를 때까지). */
        [[nodiscard]] static bool removeNode( AudioGraphDef& inoutDef, uint32 nodeIndex );
        /** @brief 노드 이름이 @p oldName 에서 @p newName 으로 바뀌었을 때 다른 노드의 입력과 그래프 출력의 이름을 함께 바꿉니다(속성 그리드에서 이름을 고친 뒤). */
        static void replaceNodeReferences( AudioGraphDef& inoutDef, const hashed_string& oldName, const hashed_string& newName );

    private:
        AudioGraphDef               _editGraph;                ///< 고치는 중인 그래프 사본(파일에서 읽음)
        EditorGraphNodeIDTable      _nodeIDs;                  ///< 노드 번호 → 캔버스 id(`rebuildNodeIDs` 가 맞춘다)
        vector<uint32>              _listOrder;                ///< 처리 순서 버퍼
        AudioPlayingID              _previewID;                ///< 미리 듣기의 재생 id 다(0 = 없음).
        AudioGraphEdit              _pendingEdit;              ///< 패널이 아직 가져가지 않은 편집
        ListSelection               _selectedNode;             ///< 고른 노드 번호(-1 = 없음)
        int32                       _pendingPlacedNode;        ///< 다음 캔버스 프레임에서 위치를 정할 새 노드 번호(-1 = 없음)
        int32                       _placingNode;              ///< 이번 캔버스 프레임에 위치를 정하는 노드 번호(-1 = 없음). `beginCanvasFrame` 만 바꾼다
        const DocumentEditRecorder* _pEditRecorder{ nullptr }; ///< 편집 알림 창구(`registerDocumentEditRecorder` — 문서 패널이 쥔다)
    };
} // namespace sw::editor
