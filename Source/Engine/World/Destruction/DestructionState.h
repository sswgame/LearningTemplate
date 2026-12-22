/**
 * @file DestructionState.h
 * @brief 파괴되는 오브젝트 하나의 구조 상태입니다. 어느 묶음이 갈라졌는지(활성 노드), 어느 연결이 끊겼는지, 그래서 무엇이 한 덩어리(그룹)로 움직이고 무엇이 땅(앵커)에 붙어 있는지를 담습니다.
 *        2D 와 3D 가 함께 쓰며 물리와 렌더를 알지 못합니다.
 * @details 세 가지가 따로 있다.
 *          - 계층(묶음 레벨) 은 나눔의 굵기다. 활성 노드 하나가 한 몸으로 움직이는 단위이고, 묶음이 갈라지면 그 자식들이 활성 노드가 된다(`breakNode`).
 *            갈라졌다고 떨어지지는 않는다. 자식끼리의 연결이 그대로면 같은 덩어리다.
 *          - 연결(맞닿은 면) 이 떨어짐을 정한다. 활성 노드가 서로 다른 두 잎 사이의 연결만 끊길 수 있다. 갈라지지 않은 묶음 안은 한 몸이다.
 *          - 앵커(땅이나 고정 볼륨에 닿은 잎)가 지지를 정한다. 연결로 앵커까지 이어진 덩어리는 붙어 있고(정적),
 *            끊겨서 앵커와 떨어진 덩어리는 떨어진다(동적 그룹).
 *            붙어 있는 덩어리는 무게를 앵커 쪽으로 흘려 보내고, 지지 세기를 넘는 연결을 끊는다(무너짐).
 *
 *          모든 처리는 노드, 연결, 그룹 번호 순으로 정해진 순서를 따른다.
 *          그래서 같은 그래프, 테이블, 앵커에 같은 순서의 사건을 주면 어느 기계에서도 같은 상태가 된다(`computeStateHash`).
 *          네트워크는 변환이 아니라 시드와 사건을 보낸다. 그룹 번호는 1 부터 시작해 늘기만 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Destruction/DestructionProfile.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DestructionDamageEvent;
    struct FractureGraph;

    /** @brief 한 몸으로 움직이는 활성 노드들입니다. */
    struct DestructionGroup
    {
        vector<uint32> _listNode;              ///< 활성 노드다(오름차순).
        uint32         _id{ 0 };               ///< 늘기만 하는 번호다.
        uint32         _parentID{ 0 };         ///< 갈라져 나온 그룹이다(처음 그룹은 0).
        uint32         _leafCount{ 0 };        ///< 포함한 잎 수다.
        uint8          _bAnchored{ SW_FALSE }; ///< 앵커까지 이어져 붙어 있다(정적).
    };
} // namespace sw

namespace sw
{
    /** @brief 한 번의 변경(파괴, 끊김, 피해)이 낸 결과입니다. 런타임은 이 결과로 바디와 렌더링을 고칩니다. */
    struct DestructionChange
    {
        vector<uint32> _listRemovedGroup; ///< 사라진 그룹 번호다(갈라졌다).
        vector<uint32> _listCreatedGroup; ///< 새 그룹 번호다(만든 순서).
        uint32         _brokenNodeCount{ 0 };
        uint32         _brokenLinkCount{ 0 };
        uint32         _overloadedLinkCount{ 0 }; ///< 무게로 끊긴 연결 수(`_brokenLinkCount` 에 포함)

        /** @brief 그룹이 바뀌었으면(떨어진 것이 있다) true 입니다. */
        bool hasGroupChange() const { return _listRemovedGroup.empty() == false || _listCreatedGroup.empty() == false; }
        void clear()
        {
            _listRemovedGroup.clear();
            _listCreatedGroup.clear();
            _brokenNodeCount     = 0;
            _brokenLinkCount     = 0;
            _overloadedLinkCount = 0;
        }
    };
} // namespace sw

namespace sw
{
    /** @class DestructionState @brief 파일 머리말을 참고하세요. */
    REFLECT( DevOnly )
    class SW_API DestructionState
    {
    public:
        REFLECT_BODY( DevOnly );

        /** @brief 무너짐 계산을 반복하는 상한입니다. 연결이 한 번 끊기면 하중이 다시 흐르기 때문입니다. */
        static constexpr uint32 kMaxSupportPass = 8;

        DestructionState();

        /**
         * @brief 그래프, 테이블, 중력, 앵커로 시작합니다(루트 하나가 활성이고 그룹은 하나). 그래프는 참조만 하므로 이 상태보다 오래 살아야 합니다.
         * @param gravity 무너짐 하중에 쓰는 중력 크기(m/s²)입니다. 프로필처럼 시작할 때 얼려 해시 · 스냅숏에 싣는다. 실행 중 물리 설정이 바뀌거나 서버와 클라이언트 설정이 달라도 판정이 갈리지 않는다.
         * @param listAnchoredLeaf 잎마다 0 이 아니면 앵커입니다. 비어 있으면 앵커가 없고 통째로 동적입니다.
         */
        void initialize( const FractureGraph& graph, const DestructionProfile& profile, float32 gravity, vector_reference<const uint8> listAnchoredLeaf );
        /** @brief 처음 상태로 되돌립니다(같은 그래프, 테이블, 앵커). */
        void reset();
        /** @brief 시작했으면 true 입니다. */
        bool isInitialized() const { return _pGraph != nullptr; }

        /** @brief 활성 묶음 노드를 자식들로 가릅니다. 잎이거나 활성이 아니면 false 입니다. 그룹은 다시 만듭니다. */
        bool breakNode( uint32 node, DestructionChange& outChange );
        /** @brief 잎을 떼어 냅니다. 그 잎이 활성이 될 때까지 위 묶음을 가르고, 그 잎의 연결을 모두 끊고, 앵커에서도 분리합니다. */
        bool detachLeaf( uint32 leaf, DestructionChange& outChange );
        /** @brief 연결 하나를 끊습니다. 이미 끊겼거나 두 잎이 같은 활성 노드 안이면 false 입니다. */
        bool breakLink( uint32 link, DestructionChange& outChange );
        /**
         * @brief 피해 사건 하나를 적용합니다. 바뀐 것이 있으면 true 입니다. 위치 · 변형 · 반경이 유한하지 않은 사건은 상태(사건 수 포함)를 건드리지 않고 false 입니다.
         * @details 1) 잎마다 변형을 구한다(`DestructionDamageEvent::computeLeafStrain`).
         *          2) 활성 노드마다 그 잎들의 최대 변형을 쌓고, 깊이별 임계값을 넘으면 묶음을 자식으로 가른다.
         *          이때 넘친 만큼(쌓인 값 - 임계값)의 비율을 자식에게 다시 준다. 그래서 센 피해 한 번은 여러 레벨을 지나고, 약한 피해는 큰 덩어리만 가른다.
         *          잎이 임계값을 넘으면 떨어져 나간다(`detachLeaf` 와 같다).
         *          3) 활성 노드가 다른 두 잎 사이의 연결은 두 잎 변형의 평균을 쌓고, 넓이 × `linkStrength` 를 넘으면 끊긴다.
         *          4) 맞은 그룹을 다시 나누고 지지를 계산한다. 모든 처리는 노드와 연결 번호 순이다.
         */
        [[nodiscard]] bool applyDamage( const DestructionDamageEvent& event, DestructionChange& outChange );

        const vector<DestructionGroup>& getGroups() const { return _listGroup; }
        /** @brief 번호에 해당하는 그룹을 반환합니다. 없으면 nullptr 입니다. */
        const DestructionGroup* findGroup( uint32 groupID ) const;
        /** @brief 잎이 속한 그룹 번호입니다. */
        uint32 getGroupOfLeaf( uint32 leaf ) const { return _listLeafGroup[leaf]; }
        /** @brief 잎을 포함한 활성 노드를 반환합니다. */
        uint32                    getActiveNodeOfLeaf( uint32 leaf ) const { return _listLeafActive[leaf]; }
        bool                      isNodeBroken( uint32 node ) const { return _listNodeBroken[node] != SW_FALSE; }
        bool                      isLinkBroken( uint32 link ) const { return _listLinkBroken[link] != SW_FALSE; }
        bool                      isLeafAnchored( uint32 leaf ) const { return _listLeafAnchored[leaf] != SW_FALSE; }
        float32                   getNodeStrain( uint32 node ) const { return _listNodeStrain[node]; }
        float32                   getLinkStrain( uint32 link ) const { return _listLinkStrain[link]; }
        const FractureGraph&      getGraph() const { return *_pGraph; }
        const DestructionProfile& getProfile() const { return _profile; }
        float32                   getGravity() const { return _gravity; }
        /** @brief 그룹의 질량(밀도 × 부피)과 질량 중심(메시 공간)을 반환합니다. */
        float32 computeGroupMass( const DestructionGroup& group, float3& outCenter ) const;
        /** @brief 상태 전체의 해시입니다(변형, 끊김, 그룹). 같은 사건열이면 같은 값입니다. */
        uint64 computeStateHash() const;
        /** @brief 적용한 피해 사건 수입니다. */
        uint32 getEventCount() const { return _eventCount; }

        /**
         * @brief 지금 상태를 바이트로 씁니다. 늦게 참가했거나 상태가 어긋났을 때 사건열을 처음부터 다시 돌리지 않고 바로잡는 데 씁니다.
         * @details 끊긴 노드, 연결, 앵커 잎 비트, 0 이 아닌 노드와 연결의 변형(비트 그대로), 그룹(번호, 부모, 앵커, 활성 노드), 다음 그룹 번호, 사건 수를 쓴다.
         *          잎에서 활성 노드와 그룹으로 가는 테이블은 그룹에서 다시 만든다.
         *          그래서 읽은 쪽의 `computeStateHash` 가 쓴 쪽과 같고, 뒤따르는 사건도 같은 결과를 낸다(변형이 쌓인 채로 넘어가기 때문이다).
         */
        void writeSnapshot( vector<uint8>& outBytes ) const;
        /**
         * @brief `writeSnapshot` 의 바이트로 상태를 바꿉니다. 같은 그래프로 시작한(`initialize`) 상태여야 합니다.
         * @return 매직, 버전, 중력, 노드, 연결, 잎 수가 맞지 않거나 잘렸거나 그룹이 잎을 다 덮지 않으면 false 를 반환하고 상태는 그대로입니다.
         */
        [[nodiscard]] bool readSnapshot( const uint8* pData, size_t size );

    private:
        /** @brief 잎의 연결 번호들을 반환합니다. */
        vector_reference<const uint32> getLeafLinks( uint32 leaf ) const;
        /** @brief 노드를 갈라 자식들을 활성으로 둡니다. 그룹은 다시 만들지 않으므로 호출한 쪽이 `regroup` 해야 합니다. */
        void openNode( uint32 node, DestructionChange& outChange );
        /** @brief 잎의 연결을 모두 끊고 앵커에서 분리합니다. */
        void severLeaf( uint32 leaf, DestructionChange& outChange );
        /** @brief 표시된 그룹들을 연결로 다시 나누고, 붙은 덩어리의 지지를 계산해 무너뜨린 뒤 그룹을 바꿉니다. */
        void regroup( vector<uint32>& inoutListDirtyGroupID, DestructionChange& outChange );
        /** @brief 활성 노드들을 연결로 이어진 덩어리들로 나눕니다. 덩어리마다 가장 작은 노드 순으로 정렬합니다. */
        void splitComponents( const vector<uint32>& listNode, vector<vector<uint32>>& outListComponent ) const;
        /** @brief 붙은 덩어리의 하중을 앵커 쪽으로 흘려 지지 세기를 넘는 연결을 끊습니다. 끊었으면 true 입니다. */
        bool breakOverloadedLinks( const vector<uint32>& listNode, DestructionChange& outChange );
        /** @brief 이웃한 활성 노드 하나와 맞닿은 지지 세기입니다. 같은 쌍의 연결들은 `_pairIndex` 로 묶입니다. */
        struct OverloadNeighbor
        {
            uint32  _other;
            float32 _capacity;
            uint32  _pairIndex;
        };
        /** @brief 붙은 덩어리의 노드 사이 이웃 관계(인덱스는 `listNode` 안의 위치)와, 쌍마다 연결들 · 지지 세기입니다. */
        struct OverloadGraph
        {
            vector<vector<OverloadNeighbor>> _listNeighbor;
            vector<vector<uint32>>           _listPairLink;
            vector<float32>                  _listPairCapacity;
        };
        /** @brief 이웃 쌍(작은 인덱스에서 큰 인덱스로)마다 맞닿은 넓이와 그 사이의 연결들을 구합니다. */
        void computeOverloadGraph( const vector<uint32>& listNode, OverloadGraph& outGraph ) const;
        /** @brief 앵커에서 너비 우선으로 깊이(앵커까지 몇 단계인지)를 구합니다. 큐는 너비 우선 방문 순서입니다. */
        void measureAnchorDepth( const vector<uint32>& listNode, const OverloadGraph& graph, vector<uint32>& outListDepth, vector<uint32>& outListQueue ) const;
        /** @brief 깊은 노드부터 자기 무게와 받은 하중을 얕은 이웃에게 세기 비율로 넘기고, 세기를 넘으면 그 사이를 끊습니다. 끊었으면 true 입니다. */
        bool spreadLoad( const vector<uint32>& listNode, const OverloadGraph& graph, const vector<uint32>& listDepth, const vector<uint32>& listQueue, DestructionChange& outChange );
        /** @brief 활성 노드가 앵커 잎을 포함하는지 반환합니다. */
        bool hasAnchoredLeaf( uint32 node ) const;
        /** @brief 그룹 번호의 인덱스를 반환합니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findGroupIndex( uint32 groupID ) const;

    private:
        const FractureGraph* _pGraph;
        DestructionProfile   _profile;
        float32              _gravity; ///< 시작할 때 받은 중력 크기다(해시 · 스냅숏에 싣는다).
        vector<uint8>        _listInitialAnchor;
        vector<float32>      _listNodeStrain;
        vector<uint8>        _listNodeBroken;
        vector<uint32>       _listLeafActive;
        vector<uint32>       _listLeafGroup;
        vector<uint8>        _listLeafAnchored;
        vector<float32>      _listLinkStrain;
        PROPERTY( Transient )
        vector<float32>          _listLinkLoad;
        vector<uint8>            _listLinkBroken;
        vector<uint32>           _listLeafLinkStart; ///< 잎마다 `_listLeafLinkIndex` 의 시작 위치다(잎 수 + 1).
        vector<uint32>           _listLeafLinkIndex;
        vector<DestructionGroup> _listGroup;         ///< 번호 오름차순이다.
        IDAllocator<uint32>      _groupIDAllocator;  ///< 그룹 번호(스냅숏에 다음 값이 실린다)
        uint32                   _eventCount;        ///< 적용한 피해 사건 수다(해시에 포함한다).
        vector<float32>          _listScratchStrain; ///< applyDamage 가 잎별 변형을 담는 버퍼다(재사용한다).
    };
} // namespace sw
