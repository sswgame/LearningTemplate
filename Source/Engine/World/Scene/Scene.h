#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Scene/SceneDataLayerState.h"
#include "Engine/World/Scene/SceneDocument.h"
#include "Engine/World/Scene/SubLevelSnapshot.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PrefabPartOverride;

    class StopToken; // const& 인자에만 쓴다. 기본 인자 `= {}` 는 완전한 형식이 필요해 오버로드로 나눴다
    class CameraComponent;
    class Duration;
    class GameObject;
    class GameObjectManager;
    class Material;
    class FrameTimeBudget;
    enum class ActionResult : uint8;

    /// `ObjectStateSerializer.h` 의 같은 별칭을 다시 선언한다 — 씬 헤더가 직렬화 헤더 사슬을 끌어오지 않게(형식이 다르면 컴파일이 멈춘다).
    using ObjectSavedIDMap = unordered_map<uint64, uint64>;

    /** @brief `Scene::FileIDTable::_mapFileIDMark` 의 표시 비트입니다. 비트가 하나도 없는 항목은 두지 않는다. */
    ENUM( Flags )
    enum class SceneFileIDMark : uint8
    {
        None = 0,
        Wide = 1u << 0, ///< 앵커 범위에서 온 넓은 id(`recordWide`) — 가장 큰 id 로 세지 않는다
        Held = 1u << 1, ///< 오브젝트 없이 든 id(`recordHeld`) — `set` 이 지운다
    };

    /**
     * @class GameObjectDataLayerTable
     * @brief 레이어가 붙은 오브젝트 id → 레이어 표입니다. 표를 바꾸는 길은 이 클래스의 멤버뿐이고 바꿀 때마다 개정 번호가 올라, 번호를 들고 있는 쪽(데이터 레이어 창)이 안 바뀐 프레임에 표를 다시 훑지 않는다.
     * @details 번호는 1 에서 시작해 올라가기만 한다(0 은 읽는 쪽이 "아직 세지 않음" 으로 쓴다). 번호는 값이 아니라 이 표의 것이다 — 다른 표를 대입하면 항목만 받고 제 번호를 올린다(되돌리기 · 플레이 복원 · 비우기).
     */
    class GameObjectDataLayerTable
    {
    public:
        GameObjectDataLayerTable()                                      = default;
        GameObjectDataLayerTable( const GameObjectDataLayerTable& )     = default;
        GameObjectDataLayerTable( GameObjectDataLayerTable&& ) noexcept = default;
        GameObjectDataLayerTable& operator=( GameObjectDataLayerTable other )
        {
            ++_revision;
            _mapLayer = std::move( other._mapLayer );
            return *this;
        }

        /** @brief @p objectID 의 레이어를 정합니다. 비었으면 항목을 지웁니다. */
        void set( uint64 objectID, vector<string> listLayer )
        {
            ++_revision;
            if ( listLayer.empty() )
                _mapLayer.erase( objectID );
            else
                _mapLayer[objectID] = std::move( listLayer );
        }
        void erase( uint64 objectID )
        {
            if ( _mapLayer.erase( objectID ) != 0 )
                ++_revision;
        }
        const vector<string>* find( uint64 objectID ) const
        {
            const auto it = _mapLayer.find( objectID );
            return it != _mapLayer.end() ? &it->second : nullptr;
        }
        auto   begin() const { return _mapLayer.begin(); }
        auto   end() const { return _mapLayer.end(); }
        uint64 getRevision() const { return _revision; }

    private:
        unordered_map<uint64, vector<string>> _mapLayer{};
        uint64                                _revision{ 1 };
    };

    /**
     * @class Scene
     * @brief 씬 하나의 데이터(이름 · 원본 경로 · 프리팹 출처 · 저장 ID 테이블 · 카메라 선택 · 오브젝트 매니저)를 소유합니다. 언리얼 Level/World · 유니티 Scene 에 해당하고, 오브젝트 수명은 자기 `GameObjectManager` 가 관리합니다.
     */
    class SW_API Scene
    {
    public:
        /**
         * @class FileIDTable
         * @brief 런타임 오브젝트 id 와 파일 id 를 양쪽으로 잇는 표입니다. 두 방향은 여기서만 함께 바뀝니다 — 파일 id 로 찾기가 오브젝트 수만큼 훑지 않게.
         * @details 같은 파일 id 를 다시 걸면 나중 것이 그 파일 id 의 오브젝트입니다(사라진 오브젝트의 기록이 남아 있어도 다시 지은 오브젝트를 찾는다).
         *          지금껏 쓴 가장 큰 파일 id 도 듭니다 — 올라가기만 하므로 지운 오브젝트의 id 를 다시 주지 않고, 새 id 를 줄 때 씬 전체를 훑지 않는다(언리얼 `GUObjectArray` 일련번호 ·
         *          유니티 로컬 파일 id 처럼 세는 값). 오브젝트 없이 든 씬 오브젝트(해석하지 못한 것 · 짓지 않은 레이어 · 스트리밍 셀)의 id 는 든 쪽이 `recordUsed` 로 알린다.
         *          앵커 범위에서 온 넓은 id(씬 인스턴스 멤버 · 하위 레벨 앵커)는 `recordWide` 로 알려 세지 않는다. 한 번 넓은 것으로 알린 id 는 다시 걸어도(세이브 복원) 세지 않는다.
         */
        class SW_API FileIDTable
        {
        public:
            /** @brief @p objectID 에 @p fileID 를 겁니다. 이미 다른 파일 id 가 있으면 바꿉니다. 둘 다 0 이 아니어야 합니다. */
            void set( uint64 objectID, uint64 fileID );
            /** @brief 오브젝트 없이 쓰는 파일 id 를 알립니다 — 새 id 가 이보다 크다. 0 과 넓은 id 는 세지 않습니다. */
            void recordUsed( uint64 fileID );
            /** @brief @p fileID 가 넓은 id 라고 알립니다. 걸기(`set`) 앞에 부릅니다. */
            void recordWide( uint64 fileID );
            /** @brief 오브젝트 없이 든 씬 오브젝트의 파일 id 를 알립니다. 그 id 에 오브젝트를 걸면(`set`) 빠집니다. */
            void recordHeld( uint64 fileID );
            /** @brief 파일 id 가 오브젝트 없이 들려 있으면 true 입니다(`recordHeld`). */
            bool isHeld( uint64 fileID ) const;
            /** @brief 지금껏 쓴 가장 큰 파일 id 입니다(넓은 id 제외). 없으면 0 입니다. */
            uint64 getMaxUsedFileID() const { return _maxUsedFileID; }
            void   erase( uint64 objectID );
            /** @brief 오브젝트의 파일 id 입니다. 없으면 0 입니다. */
            uint64 findFileID( uint64 objectID ) const;
            /** @brief 파일 id 의 오브젝트 id 입니다. 없으면 0 입니다. 그 오브젝트가 살아 있는지는 보지 않습니다. */
            uint64 findObjectID( uint64 fileID ) const;
            /** @brief 오브젝트 id → 파일 id 표입니다(저장이 훑는다). */
            const ObjectSavedIDMap& getFileIDs() const { return _mapObjectIDToFileID; }

        private:
            ObjectSavedIDMap                       _mapObjectIDToFileID;
            ObjectSavedIDMap                       _mapFileIDToObjectID;
            unordered_map<uint64, SceneFileIDMark> _mapFileIDMark; ///< 파일 id → 넓은 id · 든 id 표시 비트. 집합 둘을 표 하나로 합쳐 헤더가 unordered_set 을 끌지 않는다
            uint64                                 _maxUsedFileID{ 0 };
        };

        /** @brief 씬 안에서 함께 오르내리는 묶음의 종류입니다. */
        ENUM()
        enum class PartType : uint8
        {
            Cell,      ///< 스트리밍 셀 조각(하위 레벨 격자의 것 포함)
            DataLayer, ///< 데이터 레이어 묶음
            SubLevel,  ///< 하위 레벨의 앵커 · 멤버
        };

        /** @brief 오브젝트가 든 묶음 하나입니다. */
        struct Part
        {
            uint64   _anchorObjectID{ 0 }; ///< 하위 레벨의 앵커 오브젝트 id. 셀이면 그 격자의 앵커이고, 바탕 씬의 셀 · 레이어 묶음은 0 이다
            uint32   _index{ 0 };          ///< 셀 조각 번호 · 레이어 묶음 번호. 하위 레벨은 쓰지 않는다
            PartType _type{ PartType::Cell };
        };

        /**
         * @class PartMembership
         * @brief 오브젝트 id → 든 묶음입니다. 한 오브젝트는 많아야 한 묶음에 든다 — 두 묶음에 들면 한쪽이 내려갈 때 지워지고 세이브에 두 번 실린다.
         * @details 묶음을 짓고 내리는 서브시스템(스트리밍 · 데이터 레이어 · 하위 레벨)이 드러낸 오브젝트를 넣고 내릴 때 뺀다. 묶음의 오브젝트에 붙은 자식(중첩 프리팹 부품)은 표에 없고 조상으로 답한다.
         */
        class SW_API PartMembership
        {
        public:
            /** @brief 오브젝트 @p objectID 를 @p part 에 넣습니다. 다른 묶음에 있었으면 옮깁니다. */
            void set( uint64 objectID, const Part& part ) { _mapPart[objectID] = part; }
            void set( const vector<uint64>& listObjectID, const Part& part );
            void erase( const vector<uint64>& listObjectID );
            /** @brief 오브젝트를 표에서 빼고 든 묶음을 돌려줍니다. 없으면 nullopt 입니다. */
            optional<Part> take( uint64 objectID );
            /** @brief 오브젝트 자신이 든 묶음입니다(조상은 보지 않는다). 없으면 nullptr 입니다. */
            const Part* find( uint64 objectID ) const;
            /**
             * @brief @p pObject 나 함께 지워지는 조상이 든 묶음입니다. 없으면 nullptr 입니다. @p type 을 주면 그 종류만 봅니다 — 하위 레벨의 셀 오브젝트는 셀 몫이면서 앵커를 거쳐 하위 레벨 몫이다.
             * @details 부모가 지워져도 남는 것(탑승자, `GameObject::isKeptWhenParentDestroyed`)에서 걷기를 멈춘다.
             */
            const Part* findInChain( const GameObject* pObject, optional<PartType> type = nullopt ) const;

        private:
            unordered_map<uint64, Part> _mapPart;
        };

        /** @brief 쓸 수 있는 게임 카메라가 없을 때 씬이 만드는 카메라 오브젝트의 이름입니다. 시나리오 데이터가 이 이름으로 카메라를 찾는다. */
        static constexpr utf8 kDefaultGameCameraName[] = "GameCamera";

        /**
         * @brief 이름과 엔진 서비스 묶음으로 씬을 만듭니다. 씬 매니저가 자기 묶음을 넘깁니다.
         * @details 묶음은 씬이 들고(기본 머티리얼 · 프리팹 캐시) 자기 오브젝트 매니저에 그대로 넘깁니다(물리 · 오디오 · 에셋). 빈 칸의 일은 건너뜁니다.
         */
        Scene( string_view name, const SceneEngineSubsystems& services );
        /** @brief 이름으로 씬을 만듭니다. 서비스 묶음은 바인딩된 표에서 한 번 읽습니다(`SceneEngineSubsystems::makeFromBoundEngine`) — 테스트용입니다. 엔진 · 게임 프레임워크 코드(쿠커 · 초상화 · 넷 시뮬레이션 하니스)는 묶음을 받는 생성자를 씁니다. */
        explicit Scene( string_view name );
        /** @brief 씬을 해제합니다. 붙들고 있던 GPU · 머티리얼 자원과 오브젝트 · 스트리밍 셀을 여기서 놓습니다(정리하는 길은 소멸 하나). */
        virtual ~Scene();

        /**
         * @brief 기본 머티리얼을 얻고 기본 카메라를 겁니다. 메시 기본값은 렌더 쪽이 겁니다(`ISceneRenderBinding::applySceneDefaults`).
         * @details 매니저가 받는 씬은 받아들이는 길(`SceneSubsystem::applyScene`)이 부릅니다 — 매니저 밖에서 부르는 것은 단위 테스트뿐입니다.
         */
        [[nodiscard]] bool initialize();

        /**
         * @brief 씬 문서(SceneDocument)의 씬 오브젝트 · 프리팹을 스폰하고 계층 구조를 만듭니다.
         * @details 모든 씬 오브젝트를 하나의 묶음(`ObjectStateBatch`, 파일 id 공간)으로 읽고 끝에서 한 번에 잇습니다 — 자식이 부모보다 앞에 적혀도 된다.
         *          씬 오브젝트의 파일 id 는 오브젝트의 런타임 id 와 짝지어 들고 있다가(`collectSavedIDMap`) 저장할 때 같은 값을 다시 씁니다.
         *          프리팹 씬 오브젝트는 프리팹의 원형 상태에 덮어쓴 것(`GameObjectNode::_prefabOverrideXML`)을 얹어 짓습니다 — 프리팹을 고치면 퍼집니다.
         *          전체 상태가 실린 프리팹 씬 오브젝트는 그 상태가 기준입니다. 프리팹 씬 오브젝트를 만든 뒤 그 프리팹의 중첩 인스턴스를 부품으로 스폰합니다
         *          (`PrefabCache::spawnNestedInstances`) — 부품은 씬 파일에 없고 로드할 때마다 원본에서 다시 만듭니다.
         */
        [[nodiscard]] bool instantiate( const SceneDocument& doc );
        /** @brief `instantiate` 를 @p stopToken 이 멈추라고 하면 도중에 그만두는 판입니다(배경 로드). */
        [[nodiscard]] bool instantiate( const SceneDocument& doc, const StopToken& stopToken );
        /** @brief 여러 프레임에 나눠 짓는 스트리밍 셀 하나의 진행입니다(`beginCellBuild`). 정의는 Scene.cpp — 배치 · 커서 · 셀이 따로 든 등록 줄입니다. 버리면 배치를 연결하지 않고 놓습니다(지은 오브젝트는 부르는 쪽이 `unloadCell` 로 내린다). */
        struct CellBuild;
        /**
         * @brief 스트리밍 셀 하나(@p listNode)를 씬 오브젝트 단위로 나눠 짓기 시작합니다(`SceneStreamingSubsystem` 이 부릅니다 — 언리얼 레벨 스트리밍의 시간 나눈 AddToWorld).
         * @details @p listNode 는 짓기가 끝나거나 버려질 때까지 살아 있어야 합니다(배치가 씬 오브젝트를 가리킨다).
         */
        [[nodiscard]] shared_ptr<CellBuild> beginCellBuild( const vector<SceneDocument::GameObjectNode>& listNode );
        /**
         * @brief 셀을 이어 짓습니다. @p budget 이 다 차면 멈춥니다(무제한이면 끝까지). @p bForceProgress 면 예산이 다 찼어도 씬 오브젝트 하나는 짓습니다(멈추지 않게).
         * @details 남은 동안 지은 오브젝트는 드러나지 않는다(`GameObjectManager::stageGameObjects` — 병합 · 틱 · 시작 · 순회 밖, 등록은 셀이 미뤄 든다). 다 지으면 셀의 씬 오브젝트는 같은 셀이나
         *          늘 올라 있는 씬 오브젝트를 파일 id 로 가리키므로 지금 씬의 그 오브젝트를 배치에 기록해 잇고, 숨긴 것을 드러내 한 번에 등록한다 — 반쯤 지은 셀의 참조가 보이지 않는다(언리얼 레벨 가시성 단계).
         *          지은 오브젝트 id(씬 오브젝트마다 하나, 부품 제외)를 @p inoutListObjectID 에 더한다 — 실패 · 버림에도 남아 부르는 쪽이 `unloadCell` 로 내린다.
         */
        [[nodiscard]] ActionResult continueCellBuild( CellBuild& build, const FrameTimeBudget& budget, bool bForceProgress, vector<uint64>& inoutListObjectID );
        /** @brief 셀 짓기(`continueCellBuild`)가 지은 오브젝트를 함께 내려가는 것(`collectCellGroup` — 중첩 프리팹 부품 · 붙은 자손)까지 지우고 파일 id · 프리팹 기록을 뺍니다. */
        void unloadCell( const vector<uint64>& listObjectID );
        /**
         * @brief 루트 @p root 와 자손을 셀 · 데이터 레이어 묶음 · 하위 레벨에서 빼고 늘 올라 있게 합니다 — 그 단위가 내려가도 남습니다(씬 전환을 넘는 오브젝트, `SceneSubsystem::markPersistent`).
         * @details 유니티 `DontDestroyOnLoad` 가 오브젝트를 원래 씬에서 떼어 내는 자리다. 뺀 뒤에도 파일 id 는 그대로다.
         */
        void releaseFromParts( GameObject& root );
        /**
         * @brief 오브젝트(@p listObjectID — 셀 짓기가 지은 것 · 셀로 옮겨 온 것)의 지금 상태를 셀 씬 오브젝트로 씁니다(비우고 채웁니다). 스트리밍이 셀을 내리기 전 · 세이브에 실을 때 부르고, 다시 올릴 때 이것으로 짓는다(셀 상태 보존).
         * @details 함께 내려가는 것(`collectCellGroup`: 중첩 프리팹 부품 · 플레이 중 붙인 자손)도 저마다 씬 오브젝트로 뜨고, 다시 지을 때 부품을 프리팹에서 다시 스폰하지 않는다 — 부품의 런타임 칸 · PROPERTY 밖 상태 · 지운 부품이
         *          그대로 돌아온다(언리얼 레벨 스트리밍은 차일드 액터도 레벨의 액터로 남긴다). 파일 id 가 없던 것은 여기서 받는다.
         *          저장과 같은 길이다(`serializeToDocument` 의 씬 오브젝트 쓰기) — 프리팹 씬 오브젝트는 원형과 다른 것만(`PrefabOverrides` 델타), 그 밖은 전체 상태를 적되 목적은 `SerializePurpose::Snapshot` 이다
         *          (런타임 칸까지 — 씬 오브젝트의 `_statePurpose` 가 그 목적으로 읽게 한다). 파일 id · 레이어 · 인스턴스 앵커를 그대로 둔다(셀에 드는 런타임 스폰은 스트리밍이 먼저 파일 id 를 준다). 상태는 이미 평평한 파일 id 라
         *          id 범위는 0 이다. 플레이 중 지운 오브젝트는 적지 않아 다시 올려도 없다(언리얼 레벨 스트리밍의 상태 보존 · 세이브 델타와 같은 생각).
         * @return 모든 오브젝트의 컴포넌트 상태(`ComponentStateCodec::captureObject`)를 떴으면 true 입니다. 못 뜬 오브젝트의 노드는 지우지 않고 `_bStateLost` 로 표시해 둔다 —
         *         내리는 쪽은 그 노드 뒤로 오브젝트를 지우므로 노드까지 빼면 오브젝트가 통째로 사라진다. 세이브에 싣는 쪽은 false 를 받으면 그 몫을 싣지 않는다.
         */
        [[nodiscard]] bool captureCellNodes( const vector<uint64>& listObjectID, vector<SceneDocument::GameObjectNode>& outListNode );
        /**
         * @brief 곧 내릴 오브젝트를 뜹니다 — 함께 내려가는 것마다 `GameObjectEvents::_unloading` 을 낸 뒤의 `captureCellNodes` 입니다. 내리는 쪽은 이것으로 뜨고 `unloadCell` 을 부릅니다.
         * @details 세이브에 싣는 뜨기(오브젝트가 남는다)만 `captureCellNodes` 를 바로 부른다. 상태를 못 뜬 오브젝트가 있어도 내림은 막지 않는다(막으면 내리는 쪽이 매 프레임 같은 오브젝트로 다시 시도해 오류만 쏟는다).
         *          그 노드가 `_bStateLost` 로 남아, 들고 있다가 세이브에 실을 때 거절된다(`SceneDocument::writeSavedNodes`).
         */
        void captureNodesForUnload( const vector<uint64>& listObjectID, vector<SceneDocument::GameObjectNode>& outListNode );
        /** @brief 씬 세계 시계가 흐른 시간입니다 — 상태를 떠 두고 내린 때를 적는다(스트리밍 셀 · 하위 레벨). */
        Duration getWorldTime() const;
        /** @brief 다시 지은 오브젝트에 내려가 있던 시간 @p away 를 넘깁니다(`ITimeCatchUp`). 0 이하면 할 일이 없습니다. */
        void catchUpObjects( const vector<uint64>& listObjectID, GameSeconds away ) const;
        /** @brief 데이터 레이어 묶음의 씬 오브젝트를 이 씬에 더해 짓습니다(`SceneDataLayerSubsystem` 이 부릅니다). 셀과 같은 길이고, 프리팹을 찾지 못한 씬 오브젝트는 보관합니다(저장이 다시 쓴다). 내릴 때는 `unloadCell` 입니다. */
        [[nodiscard]] bool instantiateLayerNodes( const vector<SceneDocument::GameObjectNode>& listNode, vector<uint64>& outListObjectID );
        /**
         * @brief 처음 상태와 상관없이 모든 데이터 레이어를 켜고 @p doc 을 짓습니다(`instantiate`). 쿠커 · 저장의 기준 씬이 씁니다 — 모든 씬 오브젝트를 지어 봐야 상태 · 자리 · 참조를 안다.
         * @details 켜기와 짓기가 한 호출이다. 켜기를 따로 두면 빠뜨린 쿠커가 끈 레이어의 오브젝트를 조용히 빼고 굽는다.
         */
        [[nodiscard]] bool instantiateAllDataLayers( const SceneDocument& doc );
        /**
         * @brief 현재 씬의 오브젝트 상태를 씬 문서(SceneDocument)로 직렬화합니다. 부착은 부모의 파일 id 로 적습니다.
         * @details 프리팹 인스턴스는 프리팹 경로와 프리팹 원형과 다른 것만 적습니다(`PrefabOverrides` — 언리얼 · 유니티의 프리팹 인스턴스와 같다).
         *          프리팹을 읽지 못하면 전체 상태를 적고(다음 로드가 그 상태로 짓는다) 읽은 덮어쓰기도 원문 그대로 남깁니다.
         *          중첩 프리팹 부품(`PrefabInstanceRegistrySubsystem`)은 그것을 다시 스폰할 인스턴스 아래에 있으면 적지 않습니다. 인스턴스 밖으로 옮겼거나 인스턴스가
         *          프리팹 연결을 끊었으면 그 부품을 자기 프리팹의 인스턴스 씬 오브젝트로 적습니다(유니티의 Unpack 과 같다).
         *          주의: 씬에서 부품을 고친 것은 남지 않고(부품을 고치려면 바깥 프리팹에 적용한다), 부품에 붙인 다른 오브젝트는 다시 열면 루트로 떨어집니다.
         *          셀로 나눈 쿠킹본에서 지은 씬(셀을 스트리밍하는 씬)은 쓰지 않고 false 입니다 — 내려가 있는 셀의 씬 오브젝트가 빠진다.
         *          씬 인스턴스의 멤버는 씬 오브젝트로 적지 않고, 내부 씬과 다른 것을 맨 위 앵커의 `<Part path>` 로 적습니다(프리팹 부품과 같은 모델). 멤버를 지운 것은 남지 않습니다(프리팹 부품 · 유니티와 같다).
         *          짓지 않은 레이어 묶음의 씬 오브젝트는 문서 그대로 다시 적습니다.
         */
        [[nodiscard]] bool serializeToDocument( SceneDocument& outDoc );
        /**
         * @brief 씬 상속 저장(`SceneDocument::saveDelta`)에 넘길 두 문서를 만듭니다. @p inoutDoc(`serializeToDocument` 가 쓴 이 씬)의 물려받은 씬 오브젝트를 바탕 상태 + 덮어쓴 것으로 바꾸고,
         *        부모(`Assembly::_baseScenePath`)를 지어 같은 꼴로 @p outParent 에 씁니다.
         * @details 물려받은 씬 오브젝트를 전체 상태로 적으면 부모를 고쳐도 퍼지지 않고, 대상 없는 덮어쓰기를 잃으며, 부모 파일도 덮어쓰기를 적은 두 단 사슬에서는 그 덮어쓰기가 저장한 값 위에 다시 얹힌다.
         * @return 부모를 읽거나 짓지 못하면 false 입니다(까닭은 로드가 남긴다). 그때 @p inoutDoc 은 그대로입니다.
         */
        [[nodiscard]] bool tryMakeInheritedDocuments( SceneDocument& inoutDoc, SceneDocument& outParent );
        /**
         * @brief 살아 있는 오브젝트마다의 파일 id 표(런타임 id → 파일 id)를 채웁니다. id 가 없는 오브젝트(새로 만든 것)에는 여기서 줍니다.
         * @details 파일 id 는 한 번 정하면 그 오브젝트가 사라져도 다시 쓰지 않습니다 — 남은 참조가 새 오브젝트를 가리키지 않게. 쿠커 · 저장이 씁니다.
         */
        void collectSavedIDMap( ObjectSavedIDMap& outMap );
        /** @brief 파일 id → 살아 있는 오브젝트 표를 채웁니다(`collectSavedIDMap` 을 뒤집은 것). 셀 나누기 · 쿠커가 씁니다. */
        void collectObjectsByFileID( unordered_map<uint64, GameObject*>& outMap );
        /**
         * @brief 오브젝트의 파일 id 를 반환합니다. 아직 없으면(새로 만든 오브젝트) 지금 줍니다 — `collectSavedIDMap` 과 같은 규칙(이 씬이 쓴 어느 id 보다 크다)입니다.
         * @details 파일을 넘는 참조(`GameObjectReference`)가 대상을 적을 때 씁니다. 없는 오브젝트나, 인스턴스가 다시 스폰하는 중첩 프리팹 부품(씬이 씬 오브젝트로 저장하지 않는다)이면 0 입니다. 다음 저장이 그 id 를 그대로 씁니다.
         */
        [[nodiscard]] uint64 getOrAssignFileID( uint64 objectID );
        /** @brief 오브젝트에 이미 준 파일 id 입니다. 주지 않았으면 0 입니다(`getOrAssignFileID` 와 달리 새로 주지 않는다 — 참조가 있는지 묻는 쪽이 씁니다). */
        [[nodiscard]] uint64 findFileID( uint64 objectID ) const;
        /**
         * @brief 세이브 복원이 매니저를 비우고 오브젝트를 다시 만든 뒤 부릅니다(`GameStateSnapshot::readEnvelope`). 사라진 오브젝트의 기록(파일 id · 프리팹 · 인스턴스 · 레이어)을 버리고 @p listFileID(`_objectID` 는 다시 만든, 이 실행의 id)의 파일 id 를 다시 붙입니다.
         * @details 다른 실행의 세이브는 오브젝트가 새 id 를 받는다 — 다시 붙이지 않으면 스트리밍 셀이 늘 올라 있는 오브젝트를 파일 id 로 찾지 못한다(셀의 참조가 빈다).
         */
        void rebindRestoredFileIDs( const vector<SceneDocument::StateReference>& listFileID );
        /**
         * @brief 오브젝트 @p objectID 에 바깥이 정한 파일 id @p fileID 를 붙입니다(런타임 하위 레벨의 앵커 — `SceneSubLevelSubsystem`, 이름에서 정한 넓은 id).
         * @return id 가 0 이거나 다른 살아 있는 오브젝트가 그 id 를 쓰면 false 입니다(붙이지 않는다). 막 만든(병합 전) 오브젝트에도 붙일 수 있다.
         */
        [[nodiscard]] bool assignFileID( uint64 objectID, uint64 fileID );
        /**
         * @brief 오브젝트 없이 들게 된 씬 오브젝트 @p listNode 의 파일 id 를 알립니다(짓지 않은 레이어 묶음 · 스트리밍 셀). 새 오브젝트의 파일 id 가 이와 겹치지 않습니다.
         * @details 겹치면 그 씬 오브젝트가 오를 때 참조가 엉뚱한 오브젝트에 붙는다. 인스턴스 멤버의 넓은 id 는 세지 않는다(`SceneDocument::computeMaxFileID`).
         *          그 파일 id 들은 오브젝트가 다시 설 때까지 "내려가 있음" 으로 답한다(`isFileIDHeld`).
         */
        void recordHeldFileIDs( const vector<SceneDocument::GameObjectNode>& listNode );
        /**
         * @brief 파일에 남은(색인만 읽은) 셀 씬 오브젝트의 파일 id @p listFileID(`StreamingCell::_listFileID`)를 알립니다. 새 파일 id 는 @p maxFileID 보다 크다.
         * @param maxFileID 셀 씬 오브젝트의 가장 큰 파일 id(`SceneDocument::_maxCellFileID`, 인스턴스 멤버의 넓은 id 는 세지 않은 값)
         */
        void recordHeldFileIDs( const vector<uint64>& listFileID, uint64 maxFileID )
        {
            _assembly._fileIDTable.recordUsed( maxFileID );
            for ( const uint64 fileID : listFileID )
            {
                _assembly._fileIDTable.recordHeld( fileID );
            }
        }
        /** @brief 바깥이 정한 넓은 파일 id(하위 레벨 앵커)를 알립니다 — 새 파일 id 셈에서 뺀다. 그 id 로 짓거나 붙이기 앞에 부릅니다. */
        void recordWideFileID( uint64 fileID ) { _assembly._fileIDTable.recordWide( fileID ); }
        /** @brief 파일 id 의 살아 있는 오브젝트 id 입니다. 이 씬에 없으면(지운 오브젝트 · 내려간 스트리밍 셀) 0 입니다. */
        [[nodiscard]] uint64 findObjectIDByFileID( uint64 fileID ) const;
        /**
         * @brief 파일 id 의 오브젝트가 이미 살아 있는 노드를 @p inoutListNode 에서 뺍니다. 셀 · 하위 레벨을 다시 지을 때 부릅니다. @p keepFileID(하위 레벨 앵커)는 남깁니다.
         * @details 들고 나간 오브젝트는 같은 파일 id 로 살아 있다. 문서를 다시 읽어 또 지으면 둘이 된다(언리얼 월드 파티션처럼 액터 id 하나에 개체 하나).
         */
        void removeLiveNodes( vector<SceneDocument::GameObjectNode>& inoutListNode, uint64 keepFileID = 0 ) const;
        /** @brief 파일 id 의 씬 오브젝트가 오브젝트 없이 들려 있으면(짓지 않은 레이어 · 내려간 셀 · 짓지 않은 하위 레벨) true 입니다. 지운 오브젝트와 가른다(`GameObjectReference::resolveInScene`). */
        [[nodiscard]] bool isFileIDHeld( uint64 fileID ) const { return _assembly._fileIDTable.isHeld( fileID ); }

        /**
         * @brief 활성 씬의 GameObject 를 병렬로 틱합니다.
         * @note 짝이 되는 `render()` 는 없습니다. 씬은 그리는 쪽을 모릅니다. 게임 스레드가 씬에서 스냅샷을 뽑아
         *       (`GPUSceneBuilder`) 패킷으로 넘기고, 렌더 스레드가 그것만 보고 그립니다.
         */
        virtual void update( GameSeconds deltaTime );
        /**
         * @brief 활성 게임 카메라를 (다시) 고르고, 쓸 만한 게임 카메라가 하나도 없으면 GameCamera 를 만듭니다.
         * @details 게임 스레드가 프레임마다 부릅니다(카메라 레지스트리의 몇 개를 도는 값입니다). 직접 고른 카메라(`setActiveGameCamera`)가
         *          살아 있고 켜져 있으면 그것이, 아니면 레지스트리의 규칙(`CameraRegistry::selectCamera`, 역할 Game · 우선순위)이 고릅니다.
         *          매 프레임 다시 고르므로 나중에 생긴 더 높은 우선순위의 카메라 · 꺼진 카메라 · 역할이 바뀐 카메라를 따라갑니다. 이미 있는
         *          `kDefaultGameCameraName` 의 위치 · 렌즈는 건드리지 않습니다(만들 때만 기본값을 씁니다).
         * @return 고른 카메라가 있으면 true 입니다(오브젝트 관리자가 없으면 false). 실패가 아니라 "골랐나" 이므로 버려도 됩니다 — 렌더 경로가 `getActiveGameCamera` 로 다시 봅니다.
         */
        bool resolveActiveGameCamera();

        /** @brief 마지막 로드/저장 경로를 설정합니다. */
        void setSourcePath( string_view path ) { _sourcePath = path; }
        /**
         * @brief 다음 `instantiate` 의 등록 · 로드 뒤 처리를 `finishHeldRegistration` 까지 쥡니다. 워커에서 짓는 비동기 로드가 짓기 전에 부릅니다.
         * @details 훅(`onRegister` · `onPostLoad`)은 게임 스레드에서만 돈다 — 씬을 받는 쪽(`SceneSubsystem::applyScene`)이 끝낸다.
         */
        void deferRegistration();
        /** @brief 쥔 등록이 있으면 부릅니다(게임 스레드). 없으면 아무것도 하지 않습니다. */
        void finishHeldRegistration();
        /** @brief 쥔 등록을 @p maxCount 개까지, 시작한 @p budget 이 닳을 때까지 부릅니다(`GameObjectManager::processDeferredRegistration`, 0 은 개수 한도 없음). 쥔 것이 없거나 다 끝나면 true 입니다(게임 스레드). */
        [[nodiscard]] bool processHeldRegistration( uint32 maxCount, const FrameTimeBudget& budget );
        /** @brief 활성 게임 카메라를 직접 고릅니다. 그 카메라가 살아 있고 켜져 있는 동안 레지스트리의 선택보다 먼저입니다(nullptr 이면 해제). */
        void setActiveGameCamera( CameraComponent* pCamera );
        /** @brief 씬 오브젝트를 프리팹 에셋 경로와 판(`PlacedPrefab::_sourceHash`)에 새로 연결합니다. 경로를 비우면 연결을 끊습니다. */
        void setGameObjectPrefabPath( uint64 objectID, string_view prefabPath, uint64 sourceHash );
        /** @brief 씬 오브젝트의 데이터 레이어를 바꿉니다(에디터). 다음 저장에 적힙니다. 인스턴스 멤버는 바꾸지 않고 false 입니다 — 레이어는 파일의 씬 오브젝트에 붙는다. */
        [[nodiscard]] bool setGameObjectDataLayers( uint64 objectID, vector<string> listLayer );

        /**
         * @brief 월드 원점입니다 — 오브젝트의 자리는 이 원점 기준 로컬이다(절대 = 로컬 + 원점). 처음은 0 이다. 서버 · 세이브 · 쿠킹본 · 셀 격자는 절대 좌표다.
         * @details 언리얼 World Origin Rebasing(`UWorld::OriginLocation`)과 같은 모델 — 큰 월드에서 카메라 둘레의 float 정밀도를 지킨다.
         */
        const double3& getWorldOrigin() const;
        /**
         * @brief 월드 원점을 @p newOrigin 으로 옮깁니다(XZ 만 — Y 는 그대로 둔다). 모든 루트 오브젝트를 (옛 원점 − 새 원점)만큼 순간이동(속도는 잇는다)하고 씬 서브시스템에 알린다(`ISceneSubsystem::onWorldOriginShifted`).
         * @details 게임 스레드 · 틱 밖에서 부른다(`Scene::update` 의 앞 — 자동 옮기기, 개발 명령 `world.origin`). 떠 둔 상태 · 세이브는 씬 오브젝트마다 적힌 원점을 들어 지을 때 맞춘다(`finishNodeBuild`).
         * @return 오브젝트 매니저가 없으면 false 입니다.
         */
        [[nodiscard]] bool shiftWorldOrigin( const double3& newOrigin );
        /** @brief 세이브 복원이 다시 만든 오브젝트가 적힌 원점을 그대로 들입니다(오브젝트는 옮기지 않는다 — 복원된 자리가 이미 그 원점 기준이다). */
        void restoreWorldOrigin( const double3& origin );

        /** @brief 월드 설정을 바꿉니다(에디터). 다음 저장에 적힙니다 — 이미 지은 씬의 스트리밍은 바뀌지 않습니다(셀은 쿠킹이 나눈다). */
        void setSceneSettings( const SceneSettings& settings ) { _assembly._sceneSettings = settings; }
        /** @brief 씬 파일에서 읽은 월드 설정입니다. */
        const SceneSettings& getSceneSettings() const { return _assembly._sceneSettings; }

        /** @brief 씬 매니저가 매긴 핸들 번호입니다(`SceneHandle::_serial` — 매니저 밖의 씬은 0). */
        uint64 getHandleSerial() const { return _handleSerial; }
        void   setHandleSerial( uint64 serial ) { _handleSerial = serial; }
        /** @brief 씬 이름을 반환합니다. */
        const string& getName() const { return _name; }
        /** @brief 마지막 로드/저장 경로(에셋 상대 또는 절대)를 반환합니다. */
        const string& getSourcePath() const { return _sourcePath; }
        /** @brief 씬이 소유한 GameObjectManager 를 반환합니다. */
        GameObjectManager* getObjectManager() const { return _objectManager.get(); }
        /** @brief @p pScene 의 오브젝트 매니저입니다. 씬이 없으면(활성 씬 없음 · 미리보기 씬을 아직 짓지 않음) nullptr 입니다. */
        static GameObjectManager* findObjectManager( const Scene* pScene ) { return pScene != nullptr ? pScene->getObjectManager() : nullptr; }
        /**
         * @brief 컴포넌트의 에셋 경로 칸이 가리키는 미리 읽을 에셋을 모읍니다(비우고 채운다, `ScenePreloadList::collect`). 쿠커가 굽는 목록과 같은 모음입니다.
         * @details 쿠킹 목록이 없는 실행(소스 Dev)은 비동기 로드 워커가 지은 씬에서 불러 그 자리를 채운다(`SceneLoadQueue::runJob`).
         */
        void collectPreloadAssetPaths( vector<string>& outListPath ) const;
        /** @brief 오브젝트가 든 묶음(셀 · 데이터 레이어 · 하위 레벨)의 표입니다. 바꾸는 쪽은 그 묶음을 든 서브시스템뿐입니다. */
        PartMembership&       getPartMembership() { return _partMembership; }
        const PartMembership& getPartMembership() const { return _partMembership; }
        /** @brief 만들 때 받은 엔진 서비스 묶음입니다. */
        const SceneEngineSubsystems& getSceneEngineSubsystems() const { return _services; }
        /** @brief 씬 기본 머티리얼입니다(`MaterialCache` 에서 빌린 것). `initialize` 가 잡지 못했으면 nullptr 입니다. */
        Material* getMaterial() const;
        /** @brief 활성 게임 카메라를 반환합니다. */
        CameraComponent* getActiveGameCamera() const;

        /** @brief 씬 오브젝트가 스폰된 프리팹 에셋 경로를 반환합니다(없으면 빈 문자열). */
        string_view getGameObjectPrefabPath( uint64 objectID ) const;
        /** @brief 씬에 놓인 프리팹 인스턴스 하나의 기록입니다. */
        struct PlacedPrefab
        {
            string _path;            ///< 프리팹 에셋 경로
            uint64 _sourceHash{ 0 }; ///< 이 인스턴스가 나온 프리팹 파일의 판(`PrefabAsset::getSourceHash`). 모르면 0 이다. 씬 파일에는 쓰지 않는다 — 다음 로드는 그때의 프리팹에서 나온다
            /** @brief 읽은 `<PrefabOverrides>` 입니다. 대상 없는 항목은 살아 있는 값에 없으므로 저장이 여기서 다시 얹습니다(`PrefabOverrides::appendUnusedEntries`). */
            string _loadedOverrideXML{};
        };
        /** @brief 떠 둔 프리팹 기록을 오브젝트에 돌려줍니다(플레이 복원 · 되돌리기 · 붙여 넣기). 경로가 비면 연결을 끊습니다. */
        void setGameObjectPrefab( uint64 objectID, PlacedPrefab placed );
        /** @brief 씬 오브젝트의 프리팹 기록입니다. 놓인 인스턴스가 아니면 nullptr 입니다. */
        const PlacedPrefab* findGameObjectPrefab( uint64 objectID ) const;
        /** @brief 씬 인스턴스 앵커면 넣은 씬의 에셋 id 입니다(없으면 빈 문자열). */
        string_view getSceneInstancePath( uint64 objectID ) const;
        /** @brief 씬 인스턴스 멤버면 true 입니다. */
        bool isSceneInstanceMember( uint64 objectID ) const { return ContainerUtil::contains( _assembly._mapInstanceMember, objectID ); }
        /** @brief 씬 인스턴스 멤버면 자기를 펼친 앵커의 오브젝트 id 입니다. 멤버가 아니거나 앵커가 없으면 0 입니다. */
        [[nodiscard]] uint64 findInstanceAnchorObjectID( uint64 objectID ) const;
        /** @brief 씬 오브젝트가 붙은 데이터 레이어입니다(인스턴스 멤버는 앵커의 것을 더한 것). 없으면 nullptr 입니다. */
        const vector<string>* findGameObjectDataLayers( uint64 objectID ) const;
        /** @brief 데이터 레이어 @p name 에 붙은, 지금 지어진 오브젝트를 모읍니다(비우고 채웁니다). */
        void collectObjectsOnDataLayer( string_view name, vector<uint64>& outListObjectID ) const;
        /** @brief 데이터 레이어마다 지금 지어진 오브젝트 수를 한 번 훑어 셉니다(비우고 채웁니다). 레이어 수만큼 `collectObjectsOnDataLayer` 를 부르면 레이어 수 × 오브젝트 수가 든다. */
        void countObjectsPerDataLayer( unordered_map<string, uint32>& outMapCount ) const;
        /** @brief 오브젝트 · 레이어 표의 개정 번호입니다(1 부터, 바뀔 때만 오른다). 같으면 `countObjectsPerDataLayer` 의 결과도 같다. */
        uint64 getObjectDataLayerRevision() const { return _assembly._objectDataLayerTable.getRevision(); }
        /** @brief 씬 상속의 부모입니다(루트의 `_base`). 없으면 빈 문자열입니다. */
        const string& getBaseScenePath() const { return _assembly._baseScenePath; }
        /**
         * @brief 씬이 조립 기록으로 든 에셋 경로(씬 상속의 부모 · 씬 인스턴스 앵커의 씬 · 씬 오브젝트의 프리팹 · 못 지은 씬 오브젝트의 프리팹 · 씬)를 @p mapOldToNew(옛 id → 새 id)로 바꿉니다. 바꾼 수입니다.
         * @details 에셋 리다이렉트를 런타임 메모리에 반영하는 일이라 에디터 옮기기와 런타임 핫 리로드가 같이 쓴다(언리얼 CoreRedirects 가 로드된 객체에 적용되는 자리).
         *          오브젝트 상태(컴포넌트 칸)는 부르는 쪽이 리플렉션으로 고친다 — 씬은 오브젝트 상태의 형식을 모른다.
         */
        uint32 remapAssetPaths( const unordered_map<string, string>& mapOldToNew );

        /** @brief 씬 인스턴스 멤버 하나의 기록입니다. */
        struct InstanceMember
        {
            uint64 _anchorFileID{ 0 }; ///< 자기를 펼친(가장 가까운) 앵커의 평평한 파일 id
            uint64 _idScope{ 0 };      ///< 내부 파일 id 와의 XOR 값(`GameObjectNode::_idScope`)
            string _partPath;          ///< 문서 뿌리에서의 경로(`GameObjectNode::_instancePartPath`)
            /** @brief 맨 위 씬이 이 멤버에 덮어쓴 것(`GameObjectNode::_instanceTopOverrideXML`)입니다. 대상 없는 항목은 살아 있는 값에 없으므로 저장이 여기서 다시 얹습니다. */
            string _loadedOverrideXML{};
        };

        /** @brief 씬 인스턴스 앵커 하나의 기록입니다. */
        struct SceneInstanceAnchor
        {
            string _scenePath;           ///< 넣은 씬
            string _loadedOverrideXML{}; ///< 읽은 `<PrefabOverrides>` 입니다. 내부 씬에서 사라진 대상의 `<Part>` 를 저장이 여기서 다시 얹습니다.
        };

        /**
         * @brief 씬 문서에서 읽었고 저장이 다시 쓰는데 오브젝트 상태에는 없는 것입니다(언리얼 `ULevel` · 유니티 씬 파일의 오브젝트 밖 기록 자리). 찍기 · 되돌리기 · 비우기가 이 값 하나를 통째로 다룬다 — 칸을 더할 곳은 여기뿐이다.
         * @details 프리팹 기록(`_mapPrefabSource`)은 들지 않는다. 되돌리기 · 붙여 넣기가 오브젝트마다 떠서 돌려준다(`setGameObjectPrefab`).
         */
        struct Assembly
        {
            SceneSettings                              _sceneSettings{};  ///< 씬 파일의 월드 설정(`instantiate` 가 읽고 `serializeToDocument` 가 쓴다)
            string                                     _baseScenePath;    ///< 씬 상속의 부모(문서에서 읽고 저장이 차이로 쓴다)
            unordered_map<uint64, SceneInstanceAnchor> _mapSceneInstance; ///< 앵커 오브젝트 id → 기록
            /** @brief 멤버 오브젝트 id → 기록입니다. 프리팹 경로표처럼 오브젝트 id 로 들고 있어 되돌리기 · 플레이 복원이 같은 id 로 돌아오면 그대로 맞습니다. */
            unordered_map<uint64, InstanceMember> _mapInstanceMember;
            GameObjectDataLayerTable              _objectDataLayerTable; ///< 레이어가 붙은 오브젝트 id → 레이어(`GameObjectNode::_listDataLayer`)
            /**
             * @brief 런타임 오브젝트 id → 파일 id 입니다. 읽을 때 씬 오브젝트의 id 로 채우고 저장 때 없는 것을 새로 줍니다(`collectSavedIDMap`).
             * @details 새 id 를 주는 함수(저장 · 셀 뜨기 · 참조 만들기)는 const 가 아니다 — 준 id 가 다음 저장 · 참조에 남는 씬 상태라서다.
             */
            FileIDTable                           _fileIDTable;
            vector<SceneDocument::GameObjectNode> _listUnresolvedGameObject; ///< 프리팹을 찾지 못한 씬 오브젝트(문서 그대로, 저장 때 다시 써 넣는다)
            /**
             * @brief 상태 · 덮어쓰기를 얹지 못한 씬 오브젝트의 파일 id → 읽은 씬 오브젝트입니다. 오브젝트는 남기되 저장은 오브젝트 대신 이 원문을 쓴다(일부 칸이 빠진 오브젝트를 쓰면 그 칸이 파일에서 사라진다).
             * @details 원문은 씬 파일의 것이라 오브젝트 id 가 아니라 파일 id 로 든다. 레이어를 껐다 켜거나 세이브를 읽어 오브젝트를 다시 만들어도 같은 파일 id 의 오브젝트에 그대로 붙는다.
             *          세이브에는 싣지 않는다(언리얼 · 유니티 세이브도 레벨 에셋의 데이터는 싣지 않고 에셋에서 다시 읽는다).
             */
            unordered_map<uint64, SceneDocument::GameObjectNode> _mapStateHeldNode;
            /**
             * @brief 프리팹이 아닌 씬 오브젝트의 파일 id → 상태 위에 얹은 `<PrefabOverrides>` 원문입니다(씬 상속의 자식이 적은 차이). 대상 없는 항목은 살아 있는 값에 없으므로 저장이 여기서 다시 더한다(`tryMakeInheritedDocuments`).
             * @details 보관 원문처럼 씬 파일의 것이라 파일 id 로 든다.
             */
            unordered_map<uint64, string> _mapLoadedStateDelta;
        };

        /** @brief 조립 기록과, 서브시스템이 든 레이어 · 하위 레벨 상태를 함께 찍은 것입니다. 플레이 종료 복원이 씬을 다시 만들어도 인스턴스 · 레이어 · 상속이 저장에서 풀리지 않게 들고 있습니다. */
        struct AssemblySnapshot
        {
            Assembly            _assembly;
            SceneDataLayerState _dataLayers;
            SubLevelSnapshot    _subLevels;
            double3             _worldOrigin{};
        };
        /** @brief 지금 조립 기록을 찍습니다. */
        [[nodiscard]] AssemblySnapshot captureAssembly() const;
        /** @brief @p snapshot 으로 되돌립니다. 오브젝트는 부르는 쪽이 같은 id 로 복원합니다. */
        void restoreAssembly( AssemblySnapshot snapshot );

        /**
         * @brief 읽은 원문 그대로 보관한 씬 오브젝트의 수입니다. 프리팹을 찾지 못해 만들지 못한 것(유니티의 "Missing Prefab")과 상태 · 덮어쓰기를 얹지 못한 것을 센다.
         * @details 그 씬 오브젝트는 문서 그대로 들고 있다가 `serializeToDocument` 가 다시 써 넣는다. 열고 저장하는 것만으로 데이터가
         *          사라지지 않게 하려는 것이다. 0 이 아니면 에디터 · 로그가 알려야 할 상태다. 상태를 얹지 못한 것은 오브젝트가 올라 있는 것만 센다(끈 레이어 · 지운 오브젝트는 빠진다).
         */
        size_t getUnresolvedGameObjectCount() const;

    private:
        /** @brief 게임 카메라가 원점에서 월드 설정의 거리(`SceneSettings::_originRebaseDistance`)보다 멀면 원점을 카메라 쪽으로 옮깁니다(`update` 의 앞). */
        void updateOriginRebase();
        /** @brief 붙들고 있던 GPU · 머티리얼 자원과 오브젝트를 놓습니다. 소멸자만 부릅니다(내리는 길을 소멸 하나로 둔다). */
        void shutdown();
        /** @brief 새 오브젝트에 줄 파일 id 입니다 — 이 씬이 쓴 어느 파일 id(해석하지 못한 씬 오브젝트 · 짓지 않은 레이어 씬 오브젝트 · 스트리밍 셀이 든 씬 오브젝트 포함)보다 큽니다. 인스턴스 멤버의 평평한 id 는 넓은 값이라 세지 않습니다(`FileIDTable`). */
        uint64 computeNextFileID() const { return _assembly._fileIDTable.getMaxUsedFileID() + 1; }
        /** @brief 내렸거나 사라진 오브젝트의 기록(파일 id · 인스턴스 · 레이어 · 프리팹)을 모두 뺍니다. 파일 id 로 든 보관 원문은 남는다. */
        void removeObjectRecords( uint64 objectID );
        /**
         * @brief 맨 위 앵커의 파일 id 마다 멤버에 덮어쓴 것(`<Part>` 항목)을 모읍니다(비우고 채웁니다).
         * @details 살아 있는 멤버는 내부 씬을 임시로 지어 같은 직렬화기로 쓴 상태와 비교합니다(프리팹 원형 `tryMakeBaseState` 와 같은 까닭 — 손으로 쓴 글과 비교하면 값이 같아도 다르다).
         *          대상이 없는 항목(사라진 컴포넌트 · 부품 · 내부 씬 오브젝트)은 읽은 것을 그대로 다시 적습니다(프리팹 덮어쓰기와 같다).
         *          올리지 않은 멤버(끈 레이어 · 프리팹을 못 찾음)는 읽은 값을 그대로 다시 적습니다.
         *          멤버의 프리팹 부품도 내부 씬이 세운 부품과 견줘 멤버 항목 안의 `<Part>` 로 적습니다(`PrefabCache::collectPartDifferences`).
         */
        void collectSceneInstanceParts( unordered_map<uint64, vector<PrefabPartOverride>>& outMapAnchorPart );
        /** @brief 살아 있는 값이 없어 읽은 원문을 그대로 다시 쓸 씬 오브젝트를 모읍니다(비우고 채운다). 짓지 않은 레이어 묶음, 프리팹을 찾지 못한 것, 살아 있는 상태 보관 원문 순서입니다. */
        void collectDocumentOnlyNodes( vector<const SceneDocument::GameObjectNode*>& outListNode ) const;
        /** @brief 파일 id 의 씬 오브젝트가 상태 위에 읽은 덮어쓰기(`Assembly::_mapLoadedStateDelta`)입니다. 없으면 빈 글입니다. */
        string_view findLoadedStateDelta( uint64 fileID ) const;
        /** @brief 상태를 얹지 못해 원문을 보관한 씬 오브젝트 중 그 파일 id 의 오브젝트가 지금 살아 있는 것을 파일 id 순서로 모읍니다(비우고 채웁니다). */
        void collectLiveStateHeldNodes( vector<const SceneDocument::GameObjectNode*>& outListNode ) const;
        /** @brief `instantiateNodes` 가 짓는 조각의 종류입니다. */
        ENUM()
        enum class NodeBuild : uint8
        {
            Document,  ///< 문서의 늘 올라 있는 씬 오브젝트 — 처음 짓는다
            Cell,      ///< 스트리밍 셀: 지금 씬의 오브젝트를 배치에 기록해 파일 id 로 가리킬 수 있게 하고, 프리팹을 찾지 못한 씬 오브젝트는 보관하지 않는다(셀은 다시 지어질 때마다 같은 씬 오브젝트를 낸다 — 쿠킹본은 저장하지 않는다)
            DataLayer, ///< 데이터 레이어 묶음 — 셀처럼 배치에 기록하되, 프리팹을 찾지 못한 씬 오브젝트는 보관한다(소스에서 연 씬은 저장한다)
        };
        /**
         * @brief 씬 오브젝트 목록을 한 배치로 지어 이 씬에 더합니다(`instantiate` · `instantiateLayerNodes` 의 본문). 문서 · 레이어 묶음 · 펼친 인스턴스가 이 길이고, 셀은 같은 단계(`instantiateGameObjectNode` · `finishNodeBuild`)를 프레임에 나눈다(`continueCellBuild`).
         * @param pOutListObjectID 주면 지은 오브젝트 id 를 더합니다(씬 오브젝트마다 하나, 중첩 프리팹 부품 제외).
         */
        [[nodiscard]] bool instantiateNodes( const vector<SceneDocument::GameObjectNode>& listNode, NodeBuild build, vector<uint64>* pOutListObjectID, const StopToken& stopToken );
        /** @brief 짓는 배치 하나의 상태입니다(배치 · 프리팹 원형 · 프리팹 씬 오브젝트). 정의는 Scene.cpp. */
        struct NodeBuildContext;
        /** @brief 빌린 기본 머티리얼(`MaterialCache::Handle`)입니다. 정의는 Scene.cpp — 씬 헤더가 머티리얼 헤더를 끌지 않게 한다. */
        struct DefaultMaterial;
        /**
         * @brief @p listObjectID 와 함께 내려가는 오브젝트를 모읍니다(비우고 채웁니다 — 앞이 @p listObjectID, 뒤가 중첩 프리팹 부품과 붙은 자손).
         * @details 뜨는 쪽(`captureCellNodes`)과 지우는 쪽(`unloadCell`)이 같은 것을 본다 — 뜨지 않고 지우면 그 오브젝트를 잃고, 지우지 않으면 기록이 남는다.
         */
        void collectCellGroup( const vector<uint64>& listObjectID, vector<uint64>& outListObjectID ) const;
        /** @brief 배치가 자기에게 없는 파일 id 를 이 씬에 묻게 합니다 — 셀 · 레이어 묶음이 늘 올라 있는 씬 오브젝트를 파일 id 로 가리킨다. 가리킨 것만 찾아 씬 크기와 무관하다. */
        void registerReferenceResolver( NodeBuildContext& context ) const;
        /** @brief 파일 id(0 이면 이름)의 살아 있는 오브젝트입니다. 이름은 파일 id 를 가진 오브젝트만 받습니다(저장된 이름은 파일 안의 것만 뜻한다). 없으면 nullptr 입니다. */
        GameObject* findReferenceTarget( uint64 fileID, const hashed_string& name ) const;
        /** @brief 씬 오브젝트 하나의 오브젝트를 만들고 상태를 배치에 읽습니다(연결은 `finishNodeBuild`). 프리팹을 찾지 못하면 만들지 않습니다. */
        void instantiateGameObjectNode( const SceneDocument::GameObjectNode& gameObjectNode, NodeBuild build, NodeBuildContext& context, vector<uint64>* pOutListObjectID );
        /** @brief 배치를 잇고(부착 · 핸들), 인스턴스 멤버를 앵커에 붙이고, 중첩 프리팹 부품을 스폰한 뒤 병합합니다. 잇지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool finishNodeBuild( const vector<SceneDocument::GameObjectNode>& listNode, NodeBuildContext& context );
        /** @brief 떠 둔 씬 오브젝트(@p listNode)의 PROPERTY 밖 컴포넌트 상태를 다시 지은 오브젝트에 돌려줍니다(등록을 마친 뒤). */
        void restoreComponentStates( const vector<SceneDocument::GameObjectNode>& listNode, const NodeBuildContext& context ) const;

        /** @brief 컴포넌트 핸들로 카메라를 다시 찾습니다. */
        CameraComponent* resolveCamera( TComponentHandle<CameraComponent> handle ) const;
        /** @brief 카메라 핸들을 기록합니다. */
        void storeCameraHandle( CameraComponent* pCamera, TComponentHandle<CameraComponent>& outHandle );

    private:
        uint64                        _handleSerial; ///< 씬 매니저가 씬을 받을 때 매긴다(`SceneSubsystem::applyScene`)
        string                        _name;
        string                        _sourcePath;
        Assembly                      _assembly;       ///< 씬 문서에서 읽은 조립 기록
        SceneEngineSubsystems         _services;       ///< 만들 때 받은 엔진 서비스(빌림). 오브젝트 매니저도 같은 묶음으로 만든다
        PartMembership                _partMembership; ///< 매니저의 서브시스템이 쓰므로 매니저보다 먼저 두어 나중에 사라진다
        unique_ptr<GameObjectManager> _objectManager;
        unique_ptr<DefaultMaterial>   _defaultMaterial;
        /** @brief 놓인 인스턴스의 오브젝트 id → 프리팹 기록입니다. */
        unordered_map<uint64, PlacedPrefab> _mapPrefabSource;
        uint8                               _bRegistrationHeld   : 1; ///< `deferRegistration` 이 쥔 미루기가 남았다(`finishHeldRegistration` 이 놓는다)
        uint8                               _bBuildAllDataLayers : 1; ///< `instantiateAllDataLayers` — 쿠커의 씬
        TComponentHandle<CameraComponent>   _activeGameCamera;        ///< 마지막 `resolveActiveGameCamera` 가 고른 카메라(렌더 쪽이 O(1) 로 읽는다)
        TComponentHandle<CameraComponent>   _gameCameraOverride;      ///< `setActiveGameCamera` 로 직접 고른 카메라
    };
} // namespace sw
