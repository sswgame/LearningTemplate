/**
 * @file GimmickGraphEditModel.h
 * @brief 기믹을 노드 그래프로 편집하는 모델입니다 — 노드 · 배선 · 매개변수 · 대상 오브젝트와 검증 문제, 편집할 회로 찾기와 씬에 쓰기. ImGui 를 모릅니다.
 * @details 문서는 파일이 아니라 고른 오브젝트의 `GimmickComponent` 다(유니티 ScriptMachine 의 Embedded 그래프, 언리얼 레벨 블루프린트). 고름 · 놓기 · 주석 · 복사와 붙여 넣기는 다른 그래프 창과 같은
 *          기반(`EditorGraphAssetEditModel`)이 들고, 이 모델은 회로를 찾아 읽고(`sync`) 편집을 씬의 되돌리기 한 단계로 쓴다(편집 알림 창구가 `commitToScene` 으로 간다. 언리얼 디테일 패널의 `FScopedTransaction`).
 *          컴포넌트의 배선은 "node.Port" 글이라 노드 이름을 바꾸면 끊긴다. 그래프는 노드에 id 를 주고 배선이 그 id 를 가리키게 해 두었다가 쓸 때 글로 되돌린다(이름 바꾸기가 배선을 따라간다).
 *          가리키는 노드가 없는 배선은 지우지 않고 따로 보관해 그대로 쓰며 문제로 보인다(데이터를 조용히 잃지 않는다). 검증은 컴포넌트가 로드할 때 쓰는 것과 같은 `Gimmick::validate` 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Shell/Widget/Model/EditorGraphEditModel.h"

#include "Engine/Base/SceneKey.h"
#include "Engine/Data/Asset/GraphCommentBox.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeDesc.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GimmickComponent;
    struct GimmickNodeType;
    struct GimmickParamInfo;
    class GimmickNodeRegistry;
    class ValidationContext;
} // namespace sw

namespace sw::editor
{
    /** @brief `GimmickGraphEditModel::sync` 의 결과입니다. */
    ENUM()
    enum class GimmickSyncResult : uint8
    {
        NoCircuit, ///< 선택에도 보던 오브젝트에도 회로가 없다
        Unchanged, ///< 보던 회로가 그대로다
        Reloaded,  ///< 다른 오브젝트의 회로이거나, 보던 회로가 바깥(되돌리기 · 인스펙터)에서 바뀌어 다시 읽었다
    };

    /** @brief `GimmickComponent` 가 저장하는 목록 넷입니다. 회로의 글(복사 조각 · 바깥에서 바뀌었는지 대조)은 이 형식을 직렬화한 것이라 칸을 더하면 저절로 따라간다. */
    REFLECT()
    struct GimmickGraphDesc
    {
        REFLECT_BODY();

        PROPERTY()
        vector<GimmickNodeDesc> _listNode{};
        PROPERTY()
        vector<GameObjectHandle> _listNodeTarget{}; ///< 노드 번호마다 대상. 노드보다 짧으면 나머지는 빈 대상이다
        PROPERTY()
        vector<GimmickWireDesc> _listWire{};
        PROPERTY()
        vector<GraphCommentBox> _listComment{};

        [[nodiscard]] string toXML() const;
    };

    /** @brief 편집 중인 회로의 그래프입니다. */
    struct GimmickGraph
    {
        /** @brief 그래프의 노드 하나입니다. */
        struct Node
        {
            hashed_string    _name{}; ///< 회로 안에서 하나뿐인 이름(`GimmickNodeDesc::_id`)
            hashed_string    _type{};
            string           _params{}; ///< "name=value; name=value" (컴포넌트 저장 형식 그대로)
            GameObjectHandle _target{}; ///< 비면 회로를 가진 오브젝트
            float2           _position{};
            uint32           _id{ 0 }; ///< 캔버스 노드 id
        };
        /** @brief 배선 하나입니다. 양 끝은 노드 id 입니다. */
        struct Wire
        {
            string _fromPort{};
            string _toPort{};
            uint32 _fromNode{ 0 };
            uint32 _toNode{ 0 };
            uint32 _id{ 0 }; ///< 캔버스 링크 id
            bool   _bInvert{ false };
        };

        vector<Node>            _listNode{};
        vector<Wire>            _listLink{};       ///< 두 끝 노드가 늘 있다(노드를 지우면 배선도 지운다)
        vector<GimmickWireDesc> _listOrphanWire{}; ///< 가리키는 노드가 없는 배선(저장 글 그대로)
        vector<GraphCommentBox> _listComment{};

        /**
         * @brief 저장 목록 @p desc 를 그래프로 만듭니다. 이름이 @p mapKnownID 에 있는 노드는 그 id 를 이어 받고, 나머지는 @p nextNodeID 부터 매깁니다.
         * @details 겹친 이름은 배선과 이어 받는 id 가 모두 첫 노드의 것이다. 노드 자리가 모두 (0, 0) 이면(자리를 싣기 전의 씬) `layoutNodes` 가 처음 배치를 한다 — 소리 그래프와 같은 규칙.
         */
        [[nodiscard]] static GimmickGraph fromDesc( const GimmickGraphDesc& desc, const unordered_map<hashed_string, uint32>& mapKnownID, uint32 nextNodeID );
        /** @brief 컴포넌트가 저장하는 목록입니다. 배선은 `_listLink` 다음에 `_listOrphanWire` 다. */
        [[nodiscard]] GimmickGraphDesc makeDesc() const;
        [[nodiscard]] string           toXML() const { return makeDesc().toXML(); }
        /** @brief 입력 방향(왼쪽 → 오른쪽) 층으로 노드를 배치합니다. 순환은 층 계산을 노드 수에서 끊습니다. */
        void layoutNodes();
    };

    /**
     * @class GimmickGraphEditModel
     * @brief 기믹 그래프 창의 편집 모델입니다. 파일 머리말 참고. 편집 명령은 고치지 못하면 아무것도 바꾸지 않고 까닭을 상태 줄(`getStatus`)에 둡니다.
     */
    class GimmickGraphEditModel final : public EditorGraphAssetEditModel<GimmickGraph>
    {
    public:
        /** @brief 입력 · 출력 포트는 노드 종류마다 최대 32 개입니다(`GimmickNodeType`). 핀 id 의 자리는 입력이 포트 번호, 출력이 이 값 + 포트 번호입니다. */
        static constexpr uint32 kMaxPortCount = 32;

        explicit GimmickGraphEditModel( const GimmickNodeRegistry& registry );
        ~GimmickGraphEditModel();

        // ------------------------------------------------------------------------------
        // 편집할 회로
        // ------------------------------------------------------------------------------
        /**
         * @brief 겨누는 창의 선택에서 회로를 찾고(없으면 보던 회로), 다른 회로이거나 저장 내용이 읽은 것과 다르면 다시 읽습니다.
         * @details 내용은 컴포넌트의 저장 목록 판(`GimmickComponent::_contentRevision`)이 지난번과 다를 때만 대조한다. 같은 회로를 다시 읽으면 이름이 같은 노드가 id 와 고름을 이어 받는다.
         */
        GimmickSyncResult sync();
        /** @brief 회로를 가진 오브젝트의 이름입니다. 없으면 빈 글입니다. */
        [[nodiscard]] string getOwnerName() const;
        /** @brief 회로와 같은 씬의 오브젝트 @p handle 의 이름을 @p outName 에 씁니다. 그 오브젝트가 없으면 false 입니다. */
        [[nodiscard]] bool tryGetObjectName( GameObjectHandle handle, string& outName ) const;
        /** @brief 복사 버퍼의 종류 열쇠입니다. 회로마다 달라 다른 회로에 붙지 않는다(대상 핸들은 그 씬 안에서만 뜻이 있다). */
        [[nodiscard]] const string& getClipboardType() const { return _clipboardType; }
        /** @brief 쌓인 편집을 알립니다. 배치(노드 · 주석 옮기기)는 @p bMouseDown 인 동안 미뤄 끌기 하나가 되돌리기 한 단계가 되게 합니다. 알렸으면 true 입니다. */
        bool publishEditWhenReleased( bool bMouseDown );

        // ------------------------------------------------------------------------------
        // 편집 명령
        // ------------------------------------------------------------------------------
        [[nodiscard]] const EditorGraphEditLabels& getEditLabels() const override;
        /** @brief 종류 @p type 의 노드를 @p position 에 더하고 고릅니다. 이름은 `<종류>_<n>` 입니다. 모르는 종류면 비어 있습니다. */
        optional<uint32> addNode( const hashed_string& type, const float2& position );
        /** @brief 노드 이름을 바꿉니다. 비었거나 다른 노드가 이미 쓰면 거절합니다. */
        bool renameNode( uint32 nodeID, const hashed_string& newName );
        /** @brief 매개변수 하나를 바꿉니다. @p value 가 비면 그 매개변수를 지웁니다(종류의 기본값을 씁니다). 에셋 매개변수는 경로를 받아 정체성 참조(`guid:<32자>`)로 적습니다. */
        bool setNodeParam( uint32 nodeID, string_view name, string_view value );
        bool setNodeTarget( uint32 nodeID, GameObjectHandle target );
        /** @brief 겨누는 창에서 고른 첫 오브젝트를 노드의 대상으로 둡니다. 대상은 회로와 같은 씬에 있어야 한다. */
        bool setNodeTargetToSelection( uint32 nodeID );
        /**
         * @brief 출력 포트에서 입력 포트로 배선을 더합니다. 포트가 종류에 없거나 같은 배선이 이미 있으면 거절합니다.
         * @details 같은 입력 포트로 여러 배선이 들어오는 것은 허용한다(OR). 순환은 여기서 막지 않는다 — 지연(Delay)을 지나는 고리는 정상이라 검증이 본다.
         * @return 새 배선의 id 입니다.
         */
        optional<uint32> addWire( uint32 fromNode, string_view fromPort, uint32 toNode, string_view toPort );
        /** @brief 출력 핀 @p fromPin 에서 입력 핀 @p toPin 으로 배선을 더합니다. */
        void connectPins( uint32 fromPin, uint32 toPin );
        bool setWireInvert( uint32 wireID, bool bInvert );
        /** @brief 가리키는 노드가 없는 배선을 지웁니다. */
        void removeOrphanWires();
        /** @brief 노드를 다시 배치합니다(`GimmickGraph::layoutNodes`). 캔버스는 부른 쪽이 다시 맞춘다. */
        void autoLayout();

        // ------------------------------------------------------------------------------
        // 조회
        // ------------------------------------------------------------------------------
        /** @brief 새 노드를 놓을 자리입니다. 가장 아래 노드의 한 줄 아래이고, 노드가 없으면 원점입니다. */
        [[nodiscard]] float2                 computeNewNodePosition() const;
        [[nodiscard]] const GimmickNodeType* findType( const GimmickGraph::Node& node ) const;
        [[nodiscard]] const GimmickNodeType* findTypeByNodeID( uint32 nodeID ) const; ///< 노드가 없거나 종류를 모르면 nullptr 입니다
        /** @brief 매개변수 @p paramInfo 의 보일 값입니다. 적혀 있지 않으면 빈 문자열입니다. 에셋 매개변수는 `guid:` 를 지금 경로로 풀어 보이고, 풀 수 없으면 적힌 글 그대로입니다(문제는 검증이 알린다). */
        [[nodiscard]] static string readParam( string_view params, const GimmickParamInfo& paramInfo );
        /** @brief 검증 결과를 그래프 위젯 꼴로 옮깁니다(노드 번호 0 은 회로 전체의 문제). 패널 뷰는 리플렉션 헤더를 보지 않으므로 이 꼴만 받는다. */
        void collectNodeIssues( vector<EditorGraphNodeIssue>& outListIssue ) const;

        [[nodiscard]] static uint32 makeInputPinID( uint32 nodeID, uint32 port ) { return kPinCode.encode( nodeID, port ); }
        [[nodiscard]] static uint32 makeOutputPinID( uint32 nodeID, uint32 port ) { return kPinCode.encode( nodeID, kMaxPortCount + port ); }
        /** @brief 핀 @p pinID 를 풉니다. 노드나 포트가 없으면 false 입니다. */
        [[nodiscard]] bool tryDecodePin( uint32 pinID, bool& outbInput ) const;

    private:
        static constexpr EditorGraphPinCode kPinCode{ 2 * kMaxPortCount };

        expected<ReadResult, string> readDocument( string_view path, GimmickGraph& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, GimmickGraph&& staged, ReadResult result ) noexcept override;
        [[nodiscard]] bool           readSnapshot( string_view text, GimmickGraph& outGraph ) const override;
        void                         fillDefaultNodes( GimmickGraph& /*inoutGraph*/ ) const override {} // 빈 회로는 빈 그래프다
        /** @brief 이름이 비었거나 앞 노드와 겹친 노드에 `<종류>_<n>` 이름을 줍니다. 배선은 노드 id 를 가리켜 그대로 이어진다. */
        void                   applyNodeRules( GimmickGraph& inoutGraph ) const override;
        [[nodiscard]] LinkEnds getLinkEnds( const GimmickGraph::Wire& link ) const override { return LinkEnds{ link._fromNode, link._toNode }; }
        void                   setLinkEnds( GimmickGraph::Wire& inoutLink, const LinkEnds& ends ) const override;

        /** @brief 회로가 사는 씬의 오브젝트입니다. 오브젝트 id 는 씬마다 따로라 활성 씬에서 찾지 않는다(미리보기 씬의 회로가 활성 씬의 다른 오브젝트로 풀린다). */
        [[nodiscard]] GameObject*       findGameObject( GameObjectHandle handle ) const;
        [[nodiscard]] GimmickComponent* findHeldCircuit() const;
        /** @brief 편집 알림의 받는 쪽입니다. 그래프를 회로에 쓰고 되돌리기 한 단계(@p label)로 남깁니다. 내용이 읽은 것과 같으면 단계를 남기지 않는다. */
        void commitToScene( string_view label );
        /** @brief 핀 @p pinID 가 가리키는 포트 이름입니다. 노드나 포트가 없으면 nullptr 입니다. */
        [[nodiscard]] const hashed_string* findPinPort( uint32 pinID ) const;
        /** @brief 검증 문제를 @p context 에 적습니다. 결과의 출처 id(`_sourceID`)는 문제가 난 노드 id 이고, 회로 전체의 문제면 0 입니다. */
        void validate( ValidationContext& context ) const;

    private:
        const GimmickNodeRegistry*       _pRegistry;
        unique_ptr<DocumentEditRecorder> _pSceneRecorder; ///< 기본 편집 알림 창구(`commitToScene`)
        GameObjectHandle                 _ownerHandle;    ///< 보는 회로를 가진 오브젝트
        optional<SceneKey>               _ownerScene;     ///< 그 오브젝트가 사는 씬
        IdentityToken                    _seenRevision;   ///< 마지막으로 읽거나 쓴 컴포넌트의 `_contentRevision`. 들고 있으니 옛 판의 주소가 새 판에 다시 쓰이지 않는다
        string                           _committedText;  ///< 컴포넌트에서 읽거나 쓴 내용(`GimmickGraphDesc::toXML`). 비면 이 회로를 아직 읽지 않았다
        string                           _clipboardType;
    };
} // namespace sw::editor
