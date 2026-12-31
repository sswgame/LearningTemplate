/**
 * @file RigDebugViewModel.h
 * @brief 리그 디버그 창의 ViewModel — 고른 오브젝트의 `PoseModifierComponent` 노드 · 대상 줄을 값으로 모으고(`gather`), 노드 고르기 · 가중치 · 켜짐 · 리그 저장 · 대상 기즈모 ·
 *        본 표시 · 노드 저작(더하기 · 빼기 · 칸 고치기) 명령을 받습니다. ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 계약).
 * @details 고친 가중치 · 켜짐은 실행 중인 인스턴스의 노드 복제본에 들어가고 되돌리기는 씬 단계(`EditorTransaction::pushSceneStep`)로 기록한다. "Save to rig" 는 리그 에셋
 *          (`*.rig.xml`)의 노드 `weight` · `enabled` 에 되써 넣는다(`RigSaveParams::writeToRigFile`). 대상 기즈모 상태는 뷰포트 시각화와 함께 보는 `RigTargetGizmoViewModel` 다.
 *          노드 저작은 리그 파일을 바로 고친다(파일 글 전후가 되돌리기 하나) — 파일 감시가 다시 읽어 인스턴스가 다시 묶이면 표에 보인다
 *          (언리얼 Control Rig 에디터의 노드 추가 · 유니티 Animation Rigging 의 제약 컴포넌트 추가와 대상 본 칸 자리).
 *          감시 값(`Editor.RigDebug*`)도 여기(.cpp)서 읽는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class PoseModifierComponent;
    class RigInstance;
} // namespace sw

namespace sw::editor
{
    enum class RigNodeAttributeType : uint8;

    /** @brief 창이 그릴 내용의 종류입니다. */
    ENUM()
    enum class RigDebugContent : uint8
    {
        NoRig = 0,   ///< 고른 오브젝트에 리그 컴포넌트가 없다
        RigNotReady, ///< 리그가 아직 묶이지 않았다
        Rig,         ///< 노드 · 대상 줄이 있다
    };

    /** @brief 고른 노드의 칸 한 줄입니다(리그 파일에 적힌 속성, 값만). */
    struct RigDebugAttributeRow
    {
        string               _key{};
        string               _value{};
        RigNodeAttributeType _type{}; ///< 칸이 가리키는 것(글 · 본 · 대상)
    };

    struct RigDebugEditRig;

    /** @brief 리그 디버그 창의 ViewModel 입니다. */
    class RigDebugViewModel
    {
    public:
        /** @brief 리그 디버그 창이 한 프레임 그릴 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
        struct State
        {
            /** @brief 노드 한 줄입니다(값만). */
            struct NodeRow
            {
                string         _name{};
                string         _typeName{};
                string         _bonesText{};       ///< 쓰는 본을 "첫 본 (+n)" 으로 줄인 글
                string         _weightSlot{};      ///< 가중치 슬롯 이름(없으면 빈 글)
                vector<uint32> _listBoneIndex{};   ///< 쓰는 본 번호
                float32        _weight{ 0.0f };    ///< 노드 가중치
                float32        _effective{ 0.0f }; ///< 커브 · 슬롯 · LOD 를 모두 곱한 이번 프레임 값
                uint8          _bEnabled{ SW_FALSE };
            };

            /** @brief 대상 한 줄입니다(값만). */
            struct TargetRow
            {
                string _name{};
                float3 _translation{};        ///< 보이는 오프셋(기즈모로 끄는 중이면 남겨 둔 값)
                uint8  _bOwnUnit{ SW_FALSE }; ///< 자기 유닛 대상(본 · 소켓)이라 기즈모로 옮길 수 있다
                uint8  _bGizmoOn{ SW_FALSE }; ///< 이 대상에 기즈모를 놓았다
            };

            vector<NodeRow>              _listNode{};
            vector<TargetRow>            _listTarget{};
            vector<RigDebugAttributeRow> _listAttribute{};  ///< 고른 노드의 칸(이름 · 종류 · 가중치 · 켜짐 밖). 변형 리그가 물려받기만 한 노드는 비어 있다
            vector<string>               _listBoneName{};   ///< 유닛 스켈레톤의 본 이름(본 고르기 목록, 본 번호 순)
            vector<string>               _listTargetName{}; ///< 리그의 대상 이름(대상 고르기 목록)
            vector<string>               _listNodeType{};   ///< 더할 수 있는 노드 종류(틀이 있는 등록 종류)
            string                       _status{};         ///< "Save to rig" · 노드 저작 결과 줄
            string                       _targetStatus{};   ///< 대상 기즈모 저장 결과 줄
            RigDebugContent              _content{ RigDebugContent::NoRig };
            optional<uint32>             _selectedNode;         ///< 고른 노드 번호(없으면 비어 있다)
            uint8                        _bCanSave{ SW_FALSE }; ///< 리그 파일 경로가 있다
            uint8                        _bLive{ SW_FALSE };    ///< 줄이 플레이 중인 컴포넌트의 인스턴스다. 아니면 창이 리그 파일을 묶어 본 것이라 가중치 · 켜짐 · 기즈모는 고치지 못한다

            /** @brief 칸 @p attribute 의 값을 고를 이름 목록(본 · 대상)입니다. 글로 고치는 칸이면 nullptr 입니다. */
            const vector<string>* findAttributeNames( const RigDebugAttributeRow& attribute ) const;
        };

        RigDebugViewModel();
        ~RigDebugViewModel();
        RigDebugViewModel( const RigDebugViewModel& )            = delete;
        RigDebugViewModel& operator=( const RigDebugViewModel& ) = delete;

        /** @brief 고른 오브젝트의 줄을 @p outState 에 채웁니다. 고른 오브젝트가 바뀌었으면 노드 선택과 대상 기즈모를 풉니다. */
        void gather( State& outState );
        /** @brief 노드 @p nodeIndex 를 고르거나(이미 골랐으면 풉니다). */
        void toggleNodeSelection( uint32 nodeIndex );
        /** @brief 노드 가중치를 끄는 동안 인스턴스 값을 바꿉니다(되돌리기는 `commitNodeWeight` 가 남긴다). */
        void setNodeWeight( uint32 nodeIndex, float32 weight ) const;
        /** @brief 가중치 끌기를 마칩니다 — @p weightBefore 에서 지금 값으로의 되돌리기 한 단계를 남깁니다. */
        void commitNodeWeight( uint32 nodeIndex, float32 weightBefore ) const;
        /** @brief 노드를 켜거나 끄고 되돌리기 한 단계를 남깁니다. */
        void setNodeEnabled( uint32 nodeIndex, bool bEnabled ) const;
        /** @brief 인스턴스 노드의 가중치 · 켜짐을 리그 파일에 되써 넣고 되돌리기 한 단계를 남깁니다("Save to rig"). */
        void saveToRig();
        /**
         * @brief 종류 @p typeName 의 노드를 리그 파일 끝에 더합니다. 필수 칸은 본 @p boneName(과 그 조상) · 대상 @p targetName 으로 채운다(`RigSaveParams::makeNodeXML`).
         * @details 이름은 종류 이름에서 겹치지 않게 짓는다. 틀이 없는 종류 · 조상이 모자란 본 · 대상이 필요한데 빈 경우 · 스켈레톤에 묶이지 않는 노드는 쓰지 않고 까닭을 상태 줄에 둔다.
         *          파일 글 전후가 되돌리기 한 단계다. 노드 저작 셋(더하기 · 빼기 · 칸 고치기)은 플레이 중에 거절된다(`RigSaveParams::writeToRigFile`).
         */
        void addNode( string_view typeName, string_view boneName, string_view targetName );
        /** @brief 노드 @p nodeIndex 를 리그 파일에서 뺍니다(되돌리기 한 단계). 마지막 하나는 빼지 않는다 — 노드 없는 리그는 읽히지 않는다. */
        void removeNode( uint32 nodeIndex );
        /** @brief 노드 @p nodeIndex 의 칸 @p key 를 @p value 로 고쳐 리그 파일에 씁니다(대상 본 고르기, 되돌리기 한 단계). 빈 값 · 규칙에 맞지 않는 값 · 묶이지 않는 본은 쓰지 않는다. */
        void setNodeAttribute( uint32 nodeIndex, string_view key, string_view value );
        /** @brief 대상 @p targetIndex 에 뷰포트 기즈모를 놓거나 거둡니다. 놓으면 씬 뷰가 리그 타깃 모드로, 거두면 선택 모드로 갑니다. */
        void setTargetGizmo( uint32 targetIndex, bool bOn ) const;
        /** @brief 고른 노드가 쓰는 본마다 구와 이름을 이번 프레임 디버그 드로우로 냅니다(`debugdraw.category RigDebug off` 로 끈다). */
        void submitBoneMarkers( const float4& color );

    private:
        /**
         * @brief @p modifier 의 보일 리그 인스턴스입니다. 플레이 중이면 컴포넌트의 것(@p outbLive 참), 아니면 창이 리그 파일을 유닛 스켈레톤에 묶어 둔 것입니다(없으면 nullptr).
         * @details 컴포넌트는 플레이 시작에 리그를 묶는다. 노드 저작은 플레이 밖에서만 되므로(`RigSaveParams::writeToRigFile`) 창이 편집용 인스턴스를
         *          따로 묶는다(`RigSaveParams::bindEditInstance`) — 리그 파일이나 스켈레톤이 다시 읽혔을 때만 다시 묶는다. 언리얼 Control Rig 에디터가 PIE 없이 에셋을 여는 자리다.
         */
        const RigInstance* getOrCreateShownInstance( const PoseModifierComponent& modifier, bool& outbLive );
        /** @brief 지난 `gather` 가 보인 인스턴스입니다(명령이 노드 번호를 이름으로 푼다). 없으면 nullptr 입니다. */
        const RigInstance* findShownInstance( const PoseModifierComponent& modifier ) const;
        /** @brief 노드 저작이 쓰는 목록(본 · 대상 · 종류 이름, 고른 노드의 칸)을 리그 · 스켈레톤 · 고른 노드가 바뀌었을 때만 다시 모읍니다. */
        void refreshEditLists( const PoseModifierComponent& modifier, const RigInstance& instance );

    private:
        unique_ptr<RigDebugEditRig>  _pEditRig;          ///< 플레이 밖에서 보이려고 묶어 둔 리그(`getOrCreateShownInstance`)
        string                       _status;            ///< 저장 결과 줄
        vector<RigDebugAttributeRow> _listAttribute;     ///< 고른 노드의 칸(`refreshEditLists`)
        vector<string>               _listBoneName;      ///< 유닛 스켈레톤의 본 이름
        vector<string>               _listTargetName;    ///< 리그의 대상 이름
        vector<string>               _listNodeType;      ///< 더할 수 있는 노드 종류
        IdentityToken                _listRigContentID;  ///< 목록을 모은 리그의 내용 토큰(다시 읽히면 바뀐다)
        IdentityToken                _listSkeletonID;    ///< 목록을 모은 스켈레톤의 내용 토큰
        optional<uint32>             _listAttributeNode; ///< 칸을 모은 노드 번호
        uint64                       _selectedObjectID;  ///< 고른 노드가 속한 오브젝트다(오브젝트가 바뀌면 노드 선택을 푼다)
        optional<uint32>             _selectedNode;      ///< 고른 노드 번호다(없으면 비어 있다)
    };
} // namespace sw::editor
