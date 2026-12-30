/**
 * @file AudioGraphViewModel.h
 * @brief 소리 그래프 창의 모델 — 고치는 그래프 사본, 고른 노드, 다음 그리기에서 위치를 정할 새 노드, 잇기 · 넣기 · 지우기 · 옮기기 · 이름 바꾸기 · 출력 고르기,
 *        저장(검사 통과할 때만), 미리 듣기 재생 id. ImGui 를 모릅니다.
 * @details 캔버스와 속성 그리드는 같은 모델(`AudioGraphDef` 사본)을 고친다. 연결의 기준은 받는 노드의 입력 이름 목록(`_listInput`)이고, 캔버스의 링크는
 *          그 목록을 그린 것뿐이다 — 링크 표를 따로 두면 두 표가 어긋난다. 노드마다 나가는 핀 하나와(소스가 아니면) 들어오는 핀 하나가 있고,
 *          들어오는 핀은 링크를 여럿 받는다(입력의 합). 정적 함수는 ImGui 에 의존하지 않아 EditorTest 가 테스트한다.
 *          패널(`AudioGraphPanel`)은 캔버스(imgui-node-editor) · 속성 그리드를 그리고 캔버스가 낸 id 를 넘기기만 한다 — 계층 · 인스펙터 `Model/` 과 같은 선이다
 *          (언리얼 MetaSounds 의 문서 그래프와 Slate 그래프 패널이 나뉜 것과 같다). 연결 규칙은 이 클래스의 정적 함수(4절)이고, 캔버스 id · 고름 · 놓기 · 주석은 그래프 편집 모델 기반(`EditorNamedGraphEditModel`)이 든다.
 *          연 문서의 경로 · dirty · 되돌리기는 패널의 문서 기반(`EditorDocumentPanel`)이 든다 — 모델은 고친 일을 `publishEdit` 으로 알릴 뿐이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Engine/Audio/Graph/AudioGraphDef.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DiskPath;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    /**
     * @class AudioGraphViewModel
     * @brief 소리 그래프 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class AudioGraphViewModel final : public EditorNamedGraphEditModel<AudioGraphDef>
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 복사 조각입니다. 노드 이름 목록이며, 붙여 넣기는 같은 그래프에 남은 그 노드를 복제한다(지우면 번호가 당겨져 번호로는 두지 못한다). */
        using Fragment = vector<hashed_string>;

        AudioGraphViewModel();

        // ------------------------------------------------------------------------------
        // 1) 읽기 · 쓰기 · 되돌리기 · 미리 듣기
        // ------------------------------------------------------------------------------
        // 문서 읽기는 기반의 `loadDocument` 다. 에셋 id 를 사본으로 읽고, 위치가 없는 파일은 처음 배치를 한다. 없는 파일도 `Invalid` 다(새 그래프를 만드는 길이 없다).
        /** @brief 사본을 되돌리기 글(`captureText`)로 바꿉니다. 고른 노드는 남아 있으면 이어 고릅니다. 읽지 못하면 오류를 남기고 그래프 · 고름을 그대로 두며 false 입니다(이 모델이 쓴 글이라 결함이다). */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 되돌리기 · dirty 판정에 쓰는 사본의 글입니다. */
        string captureText() const { return _graph.saveToString(); }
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

        /** @brief 속성 그리드가 사본을 고쳤습니다. */
        void markEdited() { recordEdit( "Edit Audio Graph" ); }

        // ------------------------------------------------------------------------------
        // 2) 캔버스 편집 — 캔버스가 낸 id 를 받는다
        // ------------------------------------------------------------------------------
        [[nodiscard]] const float2&                getNodePosition( uint32 nodeIndex ) const override { return _graph._listNode[nodeIndex]._editorPosition; }
        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override;
        /** @brief 핀 id 를 풉니다. 모르는 핀이면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, bool& outbInput ) const;
        /** @brief 출력 핀 @p fromPin 에서 입력 핀 @p toPin 으로 잇습니다. 규칙(소스 입력 · 겹침 · 고리)이 거절하면 false 입니다. */
        bool connectPins( uint32 fromPin, uint32 toPin );
        /** @brief 종류 @p type 의 노드를 캔버스 자리 @p canvasPosition 에 넣고 고릅니다. 다음 캔버스 프레임이 그 자리에 놓는다. */
        bool addNode( AudioGraphNodeType type, const float2& canvasPosition );
        /** @brief 링크를 먼저, 번호가 밀리지 않게 뒤 자리부터 지웁니다. */
        void applyRemovals( const vector<uint32>& listLinkID, const vector<uint32>& listNodeID ) override;

        // 복사 · 붙여 넣기 · 복제 정책(계약은 `EditorNodeGraphRules` 머리말)
        [[nodiscard]] optional<Fragment> copyFragment( vector<uint32>& inoutListNodeID ) const;
        [[nodiscard]] string             writeFragment( const Fragment& fragment ) const { return writeNodeNames( fragment ); }
        /** @brief 복사한 뒤 지운 노드는 뺀다. */
        [[nodiscard]] optional<Fragment> readFragment( string_view text ) const;
        [[nodiscard]] vector<float2>     collectFragmentPositions( const Fragment& fragment ) const;
        /** @brief 이름이 @p fragment 에 든 노드를 @p offset 만큼 비켜 복제하고 사본을 고릅니다. 노드 수 상한이면 모자란 만큼 넣지 않는다. */
        void insertFragment( const Fragment& fragment, EditorGraphEditCommand command, const float2& offset );

        // ------------------------------------------------------------------------------
        // 3) 인스펙터
        // ------------------------------------------------------------------------------
        /** @brief 고른 노드입니다. 없으면 nullptr 입니다(그리드가 바로 고친다). */
        [[nodiscard]] AudioGraphNodeDef* editSelectedNode();
        /** @brief 고른 노드를 그래프 출력으로 둡니다. */
        void setSelectedAsOutput();
        /** @brief 고른 노드 이름이 @p previousName 에서 바뀌었으면 다른 노드의 입력 · 그래프 출력도 따라가게 합니다(이름이 연결의 기준이다). */
        void followSelectedRename( const hashed_string& previousName );
        /** @brief 처리 순서(노드 번호)를 셉니다. 그래프를 고친 뒤(`recordEdit` · 사본 바꿈)에만 다시 세고 아니면 지난 결과입니다. 링크가 깨졌으면 false 입니다. */
        [[nodiscard]] bool    refreshProcessingOrder();
        const vector<uint32>& getProcessingOrder() const { return _listOrder; }

        // ------------------------------------------------------------------------------
        // 4) 캔버스 편집 판단 — 노드 · 핀 · 연결 id, 잇기 · 노드 넣기 · 복제(그래프 값만 고친다, 실패한 변경은 모델을 바꾸지 않는다)
        // ------------------------------------------------------------------------------
        /** @brief 노드의 나가는 핀 id 입니다. */
        [[nodiscard]] uint32 makeOutputPinID( uint32 nodeIndex ) const { return kPinCode.encode( makeNodeID( nodeIndex ), kOutputPinSlot ); }
        /** @brief 노드의 들어오는 핀 id 입니다. */
        [[nodiscard]] uint32 makeInputPinID( uint32 nodeIndex ) const { return kPinCode.encode( makeNodeID( nodeIndex ), kInputPinSlot ); }
        /** @brief 받는 노드 @p readerIndex 의 입력 자리 @p inputSlot 을 그린 링크 id 입니다. */
        [[nodiscard]] uint32 makeLinkID( uint32 readerIndex, uint32 inputSlot ) const { return kLinkCode.encode( makeNodeID( readerIndex ), inputSlot ); }

        /**
         * @brief 노드 이름 @p listName 을 복사 버퍼 글로 씁니다. 이름마다 `<바이트 수>:<이름>` 이라 이름에 어떤 글자(`,` · 줄바꿈)가 있어도 다시 읽힌다.
         * @details 이름은 사용자가 그리드에서 고치는 글이다. 구분자로 이으면 그 글자가 든 이름이 둘로 쪼개져 엉뚱한 노드를 붙인다.
         */
        [[nodiscard]] static string writeNodeNames( const vector<hashed_string>& listName );
        /** @brief `writeNodeNames` 글을 이름 목록으로 읽습니다. 꼴이 틀리면 비어 있습니다. */
        [[nodiscard]] static optional<vector<hashed_string>> readNodeNames( string_view text );

    private:
        /**
         * @brief 노드 @p fromIndex 의 출력을 노드 @p toIndex 의 입력에 잇습니다(받는 쪽 `_listInput` 끝에 이름을 더한다).
         * @return 받는 쪽이 소스 · 자기 자신 · 이미 이은 노드이거나 고리가 생기면 false 이고 모델은 그대로입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool connect( AudioGraphDef& inoutDef, uint32 fromIndex, uint32 toIndex );
        /**
         * @brief 종류 @p type 의 노드를 @p canvasPosition 에 넣고 번호를 돌려줍니다. 이름은 종류 이름 + 겹치지 않는 번호입니다(`Sine2`).
         * @return 노드 수 상한이면 false 이고 모델은 그대로입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool addNodeTo( AudioGraphDef& inoutDef, AudioGraphNodeType type, const float2& canvasPosition, uint32& outNodeIndex );
        /**
         * @brief 노드 @p listName 을 @p offset 만큼 비켜 복제합니다(언리얼 MetaSound · 그래프의 Duplicate). 값 · 클립은 같고 이름은 종류 이름 + 새 번호다.
         * @details 입력은 복제한 노드끼리의 것만 새 이름으로 잇는다(바깥 노드에서 오던 입력은 버린다 — 사본이 원본 신호를 몰래 더하지 않게). 노드 수 상한이면 거기서 멈춘다.
         * @return 새 노드의 이름입니다(원본 순서).
         */
        FUNCTION( TestCallable )
        static vector<hashed_string> duplicateNodesIn( AudioGraphDef& inoutDef, const vector<hashed_string>& listName, const float2& offset );
        /** @brief 모든 노드의 위치가 원점이면(처음 여는 손으로 쓴 파일) 처리 깊이를 열, 같은 깊이의 순서를 행으로 놓습니다. 놓았으면 true 입니다. 같은 그래프는 늘 같은 자리에 놓는다. */
        FUNCTION( TestCallable )
        static bool layoutIfUnplaced( AudioGraphDef& inoutDef );

    private:
        expected<ReadResult, string> readDocument( string_view path, AudioGraphDef& outStaged, string& outStatus ) const override;
        /** @brief 읽은 그래프를 사본으로 받고 고른 노드 · 놓을 노드 · 쌓인 편집을 비웁니다. */
        void                      applyDocument( string_view path, AudioGraphDef&& staged, ReadResult result ) noexcept override;
        [[nodiscard]] string_view getNodeName( uint32 nodeIndex ) const override { return _graph._listNode[nodeIndex]._name.view(); }
        void                      setNodePosition( uint32 nodeIndex, const float2& position ) override { _graph._listNode[nodeIndex]._editorPosition = position; }
        /** @brief 처리 순서에 닿는 편집을 쌓습니다(노드 · 연결 · 값). */
        void recordEdit( const utf8* pLabel )
        {
            queueEdit( pLabel );
            _bOrderStale = SW_TRUE;
        }

        // 캔버스 편집 판단에 쓰는 칸 수 · 배치 간격
        static constexpr EditorGraphPinCode kPinCode{ 4 };
        static constexpr uint32             kOutputPinSlot = 0;
        static constexpr uint32             kInputPinSlot  = 1;
        /** @brief 링크 id = 받는 노드 id 와 입력 목록의 자리입니다. 입력 수의 상한은 노드 수 상한이다. */
        static constexpr EditorGraphPinCode kLinkCode{ static_cast<uint32>( AudioGraphDef::kMaxNodeCount ) };
        /** @brief 처음 배치의 칸 간격(캔버스 좌표)입니다. */
        static constexpr float32 kLayoutColumnWidth = 240.0f;
        static constexpr float32 kLayoutRowHeight   = 130.0f;

        /** @brief 핀 id 의 노드 번호와 방향입니다. 모르는 핀이면 false 입니다(소스 노드의 들어오는 핀 포함). */
        [[nodiscard]] bool tryDecodePinID( uint32 pinID, uint32& outNodeIndex, bool& outbInput ) const;
        /** @brief 링크 id 의 받는 노드와 입력 자리입니다. 지금 모델에 없는 링크면 false 입니다. */
        [[nodiscard]] bool tryDecodeLinkID( uint32 linkID, uint32& outReaderIndex, uint32& outInputKey ) const;

        /** @brief 받는 노드의 입력 자리 하나를 지웁니다. 자리가 없으면 false 입니다. */
        [[nodiscard]] static bool disconnect( AudioGraphDef& inoutDef, uint32 readerIndex, uint32 inputSlot );

        /** @brief 노드를 지우고 다른 노드의 입력에서 그 이름을 뺍니다. 출력 노드였으면 출력이 비어 검사가 저장을 막습니다(고를 때까지). */
        [[nodiscard]] static bool removeNode( AudioGraphDef& inoutDef, uint32 nodeIndex );
        /** @brief 노드 이름이 @p oldName 에서 @p newName 으로 바뀌었을 때 다른 노드의 입력과 그래프 출력의 이름을 함께 바꿉니다(속성 그리드에서 이름을 고친 뒤). */
        static void replaceNodeReferences( AudioGraphDef& inoutDef, const hashed_string& oldName, const hashed_string& newName );

    private:
        vector<uint32>         _listOrder;        ///< 처리 순서 버퍼
        SoundPlayingID         _previewID;        ///< 미리 듣기의 재생 id 다(0 = 없음).
        uint8                  _bOrderStale  : 1; ///< `_listOrder` 가 지금 그래프의 것이 아니다(고치거나 사본을 바꿨다)
        uint8                  _bOrderSorted : 1; ///< 마지막으로 센 처리 순서가 성공했다(`_bOrderStale` 이 꺼졌을 때만 의미가 있다)
        [[maybe_unused]] uint8 _reserved     : 6;
    };
} // namespace sw::editor
