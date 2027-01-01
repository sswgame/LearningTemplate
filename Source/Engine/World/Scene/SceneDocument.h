/**
 * @file SceneDocument.h
 * @brief 씬 문서 모델과 XML/바이너리 직렬화입니다(씬 이름, 월드 설정, 씬 오브젝트 노드 목록, 프리팹 · 임베디드 상태, 쿠킹본의 스트리밍 셀).
 * @details 씬 형식 판(`SceneDocument::kAssetType._formatVersion`)보다 옛 XML 은 등록된 판 올림 단계(`FormatUpgradeStep::makeAssetXML`)로 올려 읽고, 사슬이 끊기거나 새 판이면
 *          읽지 않습니다. 판을 올릴 때 저장소의 씬도 한 번에 다시 쓴다.
 *
 *          조립 칸(씬 인스턴스 `scene` · 씬 상속 `_base` · 데이터 레이어 `layers` · `<SceneSettings>` 의 `_listDataLayer`)은 없어도 되는 칸이라 판을 올리지 않았다 — 이미 있는 씬은 그대로 읽힌다.
 *          씬 인스턴스는 읽을 때 평평한 씬 오브젝트 목록으로 펼치고(`expandSceneInstances`) 쿠킹본도 펼친 것을 담는다. 그래서 런타임의 짓는 길은 하나이고, 저장만 앵커 + 덮어쓴 것으로 되돌린다.
 *          셀과 같은 모델이다: 문서는 씬 오브젝트 목록이고, 문서를 나눈 조각을 `Scene::instantiateNodes` 한 길로 짓는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/World/Scene/SceneSettings.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SceneDocument;

    /**
     * @brief 씬 오브젝트(`<gameObjectElements><gameObjectNode id name prefab>`)의 칸입니다. 상태(`<GameObject>`)와 프리팹 덮어쓰기는 자식 원소라 서브트리째 둔다.
     * @details 파일 id 는 0 이 아니어야 한다(`Scene::serializeToDocument` 가 늘 적는다) — 부착 · 핸들이 이 값으로 부모를 가리키고 쿠커가 씬 오브젝트를 찾는다.
     */
    REFLECT()
    struct SW_API GameObjectParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        uint64 _id{ 0 };
        PROPERTY()
        string _name{};
        /** @brief 프리팹 씬 오브젝트의 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). 경로 글 칸이었을 때는 다른 칸의 `AssetRef<PrefabAsset>` `_prefab` 과 이름이 같아 GUID 이전 도구가 칸 꼴을 가르지 못했다. */
        PROPERTY()
        AssetRef<PrefabAsset> _prefab;
        /** @brief 씬 인스턴스의 앵커면 넣을 씬의 에셋 id 입니다(언리얼 Level Instance). 앵커 자리에 그 씬이 펼쳐진다. */
        PROPERTY()
        AssetRef<SceneDocument> _scene;
        /** @brief 이 씬 오브젝트가 붙은 데이터 레이어 이름들입니다(쉼표로 가른다). 모두 켜졌을 때 오른다. */
        PROPERTY()
        string _layers{};
    };

    class Archive;
    class ScopedAssetLoad;
    class AssetReadOrigin;
    class StateIO;
    class XMLDocument;
    enum class AssetFieldWrite : uint8;
    struct FormatDesc;

    /** @brief 씬 인스턴스의 멤버를 쿠킹이 묶는지입니다(`GameObjectNode::_instancePacking`). */
    ENUM()
    enum class SceneInstancePacking : uint8
    {
        Separate,     ///< 멤버를 씬 오브젝트 그대로 싣는다
        StaticMeshes, ///< 정적 메시 멤버를 인스턴스 메시로 묶는다(언리얼 Packed Level Actor)
    };

    // ------------------------------------------------------------------------------
    // SceneDocument: 씬 메타데이터와 씬 오브젝트 노드 목록
    // ------------------------------------------------------------------------------
    REFLECT( DevReflect )
    struct SceneDocument
    {
        REFLECT_BODY( DevReflect );
        /** @brief 씬 파일의 접미사입니다 — 저작 소스, 쿠킹본, 확장자 없는 이름(쿠킹본으로 읽는다). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            {".scene.xml",  AssetSuffixRole::CookSource},
            {".scene.bin",      AssetSuffixRole::Cooked},
            {    ".scene", AssetSuffixRole::CookedAlias},
        };
        /**
         * @brief 씬 에셋 종류입니다(등록은 `SceneDocument.cpp` 의 `SW_ASSET_TYPE`).
         * @details 프리팹 씬 오브젝트는 프리팹 경로 + 덮어쓴 것(`<PrefabOverrides>`)을 싣고, 씬 루트에는 월드 설정(`<SceneSettings>`, 스트리밍 여부 · 격자)이 반드시 있다.
         */
        static constexpr AssetTypeDesc kAssetType{ "Scene", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, ".scene.bin", {} };
        /**
         * @brief 쿠킹본(`.scene.bin`)의 머리 형식입니다. 판 1: 셀 색인에 파일 id 목록. 배치를 바꾸면 판을 올린다 — 쿠킹 키(`CookReflectionDigest`)가 판을 읽어 옛 쿠킹본을 다시 쓰지 않는다.
         * @details `constexpr` 대신 선언만 둔다(값은 `SceneDocument.cpp`). 이 헤더는 `Scene.h` 가 끌어 FormatDesc.h 를 포함하면 다이어트 상한을 넘는다.
         */
        SW_API static const FormatDesc kBinFormat;
        /**
         * @brief 씬 오브젝트(인스턴스 멤버 제외)의 파일 id 상한입니다. 새 id 는 가장 큰 id + 1 이라 파일 값이 상한 안이어야 0 으로 감기지 않는다.
         * @details 멤버의 평평한 id 는 앵커 범위와 XOR 한 넓은 값이라 상한을 보지 않는다(`Scene::FileIDTable::recordWide`). 2^62 는 하나씩 세어서는 닿지 않는 값이다.
         */
        static constexpr uint64 kMaxLocalFileID = uint64{ 1 } << 62;

        /** @brief 런타임 오브젝트 id 와 파일 id 의 짝입니다(떠 둔 컴포넌트 상태의 참조 `GameObjectNode::_listStateReference` · 세이브 복원 `Scene::rebindRestoredFileIDs`). */
        struct StateReference
        {
            uint64 _objectID{ 0 }; ///< 그 짝을 적은 실행의 오브젝트 id
            uint64 _fileID{ 0 };
        };

        /** @brief 씬 문서 안의 씬 오브젝트 하나입니다(프리팹 참조 또는 임베디드 GameObject 상태). */
        struct GameObjectNode
        {
            /**
             * @brief 이 파일 안에서 씬 오브젝트를 가리키는 id 입니다(유니티의 fileID 자리). 파일에 적힌 씬 오브젝트는 늘 0 이 아닙니다.
             * @details 다른 씬 오브젝트의 부착(`SceneComponent::_attachOwnerID`)이 이 값으로 부모를 가리킵니다. 런타임 오브젝트 id 와 다른 공간입니다 —
             *          씬이 런타임 id ↔ 파일 id 표를 들고 저장할 때마다 같은 값을 다시 씁니다(저장할 때마다 파일이 흔들리지 않게).
             */
            uint64 _fileID{ 0 };
            string _name;
            string _prefab;
            string _embeddedXML;
            /**
             * @brief 쿠킹된 리플렉션 바이너리 상태입니다. 비어 있지 않으면 XML 대신 이것을 씁니다.
             *
             * XML 은 사람이 고치는 원본이고 이것은 그것을 쿠킹한 것입니다. 둘 다 실리는 일은 없습니다.
             * 쿠커가 왕복 검증에 성공한 씬 오브젝트만 이쪽에 담고, 실패하면 XML 을 그대로 남깁니다.
             */
            vector<uint8> _embeddedStateBytes;
            /**
             * @brief 프리팹 인스턴스가 프리팹과 다른 점입니다(`<PrefabOverrides>` — `PrefabOverrides`). 비어 있으면 프리팹 그대로입니다.
             * @details 프리팹 씬 오브젝트는 이것만 싣고 상태(`_embeddedXML` · `_embeddedStateBytes`)는 비웁니다 — 로드가 프리팹을 지은 뒤 이것을 얹으므로
             *          프리팹을 고치면 놓인 인스턴스에 퍼집니다. 상태가 실린 프리팹 씬 오브젝트(프리팹을 읽지 못한 채 저장한 것)는 그 상태가 그대로 기준이고,
             *          이것은 부품을 스폰할 때(`<Part>`)와 다음 저장이 대상 없는 항목을 되살릴 때만 읽습니다.
             *          씬 인스턴스 앵커에서는 멤버에 덮어쓴 것(`<Part path>`)만 담습니다.
             */
            string _prefabOverrideXML;
            /** @brief 이 씬 오브젝트가 붙은 데이터 레이어 이름(정렬, 겹침 없음)입니다. 모두 켜졌을 때 오릅니다(`SceneDataLayerSubsystem`). 인스턴스 멤버는 앵커의 레이어를 더해 가집니다. */
            vector<string> _listDataLayer;
            /** @brief 씬 인스턴스의 앵커면 넣은 씬의 에셋 id 입니다. 저작 칸 — 쿠킹본은 펼친 결과만 싣고 이 칸을 비웁니다. */
            string _sceneInstance;
            /**
             * @brief 씬 인스턴스의 멤버면 그 자리의 앵커(가장 가까운)의 파일 id 입니다. 0 이면 멤버가 아닙니다.
             * @details 부모가 없는 멤버는 지을 때 이 앵커에 붙습니다(`Scene::instantiateNodes`). 쿠킹본에도 실립니다 — 프리팹 멤버의 상태는 쿠킹본에서도 프리팹 + 덮어쓴 것이라 부착이 들어 있지 않습니다.
             */
            uint64 _instanceAnchorFileID{ 0 };
            /**
             * @brief 글 상태(`_embeddedXML` · `_prefabOverrideXML` · `_listInstanceOverrideXML`)의 참조 id 를 평평한 파일 id 로 옮기는 XOR 값입니다. 0 이면 그대로입니다.
             * @details 멤버의 `_fileID` 도 내부 파일 id ^ 이 값입니다. 앵커의 파일 id 에서 정해지므로(`computeInstanceIDScope`) 같은 씬을 두 번 넣어도 id 가 겹치지 않고, 내부 씬을 고쳐도 흔들리지 않습니다.
             *          쿠킹된 바이너리 상태(`_embeddedStateBytes`)는 이미 평평한 id 라 이 값을 쓰지 않습니다.
             */
            uint64 _idScope{ 0 };
            /**
             * @brief 런타임 칸. 쿠킹된 바이너리 상태(`_embeddedStateBytes`)의 참조 id 에 XOR 하는 값입니다. 씬 파일 · 쿠킹본에서 읽은 씬 오브젝트는 0 이다(바이너리 상태는 이미 평평한 id).
             * @details 런타임 하위 레벨이 쿠킹본을 자기 앵커 범위로 옮길 때 이 칸에 그 범위를 얹는다(`SceneSubLevelSubsystem::makeMemberNodes`) — 글 상태는 `_idScope` 가 같은 일을 한다. 파일에는 쓰지 않는다.
             */
            uint64 _cookedStateIDScope{ 0 };
            /**
             * @brief 런타임 칸. 상태에 적힌 자리가 어느 월드 원점 기준인지입니다(절대 = 로컬 + 원점, `Scene::getWorldOrigin`). 씬 파일 · 쿠킹본의 씬 오브젝트는 0 이다.
             * @details 떠 둔 상태(`Scene::captureCellNodes`)는 뜬 때의 원점을 적는다. 지을 때 루트 오브젝트를 (이 값 − 지금 원점)만큼 옮겨 지금 원점 기준으로 맞춘다(`Scene::finishNodeBuild`) —
             *          목록이 섞여도(셀에 들어온 씬 오브젝트) 씬 오브젝트마다 맞는다. 세이브에 싣는다(`writeSavedNodes`).
             */
            double3 _worldOrigin{};
            /**
             * @brief 멤버가 위에서부터 차례로 받은 덮어쓰기(`<PrefabOverrides>`)입니다. 안쪽 인스턴스의 것이 먼저입니다. 프리팹 상태 · 글 상태 위에 차례로 얹습니다.
             * @details 멤버가 아닌 노드(프리팹도 아님)에서는 씬 상속의 자식이 물려받은 상태 위에 적은 차이 하나입니다. XML 쓰기가 같은 원소로 되돌려 적습니다.
             */
            vector<string> _listInstanceOverrideXML;
            /** @brief 저작 칸. 문서 뿌리에서 멤버까지의 경로입니다(`5/7/3` — 앵커 파일 id 들 / 내부 파일 id). 앞 칸이 이 문서의 앵커이고 나머지가 그 앵커의 `<Part path>` 입니다. */
            string _instancePartPath;
            /** @brief 저작 칸. 맨 위 앵커의 `<Part>` 가 이 멤버에 적은 것입니다. 안 올린 레이어의 멤버는 살아 있는 값이 없어 저장이 이것을 그대로 다시 적습니다. */
            string _instanceTopOverrideXML;
            /**
             * @brief 런타임 칸. 씬 인스턴스 앵커면 넣은 씬이 쿠킹에서 정적 메시를 묶는지입니다(내부 씬의 `SceneSettings::_packing`, 펼칠 때 정한다 — `expandSceneInstances`).
             * @details 쿠커만 읽는다(`SceneCooker::packStaticMeshes`). 파일에는 쓰지 않는다 — 정하는 곳은 내부 씬 하나다.
             */
            SceneInstancePacking _instancePacking{ SceneInstancePacking::Separate };
            /**
             * @brief 런타임 칸. 글 · 바이너리 상태를 읽을 목적입니다. 씬 파일 · 쿠킹본에서 읽은 씬 오브젝트는 `Authoring` 이고 파일에는 쓰지 않습니다.
             * @details 스트리밍이 셀을 내릴 때 떠 둔 씬 오브젝트(`Scene::captureCellNodes`)는 `Snapshot` 이다 — 런타임 칸(`RuntimeState`)까지 실려 있어 저작 목적으로 읽으면 로드 오류다.
             *          세이브에 실을 때는 스트리밍이 씬 오브젝트마다 따로 적는다(`SceneStreamingSubsystem::Grid::captureSaveState`).
             */
            SerializePurpose _statePurpose{ SerializePurpose::Authoring };
            /**
             * @brief 런타임 칸. 컴포넌트 상태를 뜨지 못한 씬 오브젝트면 true 입니다(`Scene::captureCellNodes`) — `_componentStateBytes` 가 비어 있어도 상태가 없는 것이 아니라 잃은 것이다.
             * @details 셀 · 레이어 묶음을 내릴 때는 내려가는 것을 막지 못해 이 표지로 둔다. 세이브에 싣는 쓰기(`writeSavedNodes`)가 이 노드를 거절해 잃은 상태가 세이브 성공으로 새지 않는다.
             */
            bool _bStateLost{ false };
            /**
             * @brief 런타임 칸. 컴포넌트의 PROPERTY 밖 상태(지형 편집 · 시뮬레이션)를 뜬 바이트입니다(`ComponentStateCodec::captureObject`) — 떠 둔 씬 오브젝트(`Scene::captureCellNodes`)에만 있고 다시 지은 뒤 컴포넌트에 돌려준다.
             * @details 파일에는 쓰지 않고 세이브에 싣는다(`writeSavedNodes`).
             */
            vector<uint8> _componentStateBytes;
            /**
             * @brief 런타임 칸. 떠 둔 중첩 프리팹 부품이면 그것을 스폰한 인스턴스의 파일 id 입니다(0 이면 부품이 아니다). `_nestedPrefab` · `_nestedPartKey` 와 함께 부품 기록(`PrefabNestedPart`)을 다시 세운다.
             * @details 떠 둔 프리팹 씬 오브젝트는 부품을 다시 스폰하지 않는다 — 부품도 씬 오브젝트로 떠 두었다(런타임 칸 · PROPERTY 밖 상태 · 지운 부품이 그대로다). 세이브에 싣는다(`writeSavedNodes`).
             */
            uint64 _nestedOwnerFileID{ 0 };
            string _nestedPrefab;  ///< 런타임 칸. 떠 둔 부품의 원본 프리팹 경로(`PrefabNestedPart::_prefabPath`)
            string _nestedPartKey; ///< 런타임 칸. 떠 둔 부품의 노드 키(`PrefabNestedPart::_partKey`)
            /**
             * @brief 런타임 칸. 떠 둔 프리팹 인스턴스 · 부품이 나온 프리팹의 판입니다(`Scene::PlacedPrefab::_sourceHash` · `PrefabNestedPart::_sourceHash`). 저작 씬 오브젝트는 0 이다.
             * @details 에디터가 옛 판의 인스턴스로 프리팹을 덮지 않게 쓰는 값이라 세이브에는 싣지 않는다.
             */
            uint64 _prefabSourceHash{ 0 };
            /**
             * @brief 런타임 칸. `_componentStateBytes` 에 값 그대로 실린 오브젝트 id 의 대상입니다. 다시 지으면 id 가 바뀌어 파일 id 로 지금 id 를 찾는다(`Scene::restoreComponentStates`).
             * @details 세이브에 싣는다(`writeSavedNodes`). 파일 id 가 없는 대상(파생 · 지워진 것)은 들지 않는다.
             */
            vector<StateReference> _listStateReference;
            uint64                 _stateProcessToken{ 0 }; ///< 런타임 칸. 상태를 뜬 실행(`ObjectStateSerializer::getProcessToken`). 다른 실행의 바이트면 표에 없는 id 를 0 으로 읽는다
        };

        /**
         * @brief 스트리밍하는 씬의 셀 하나와 그 셀에 놓인 씬 오브젝트입니다. 쿠킹본에만 있습니다(`SceneCooker` 가 나눈다).
         * @details 셀의 씬 오브젝트는 같은 셀의 씬 오브젝트나 기본 목록(`_listGameObjectNode`, 늘 올라 있다)의 씬 오브젝트만 파일 id 로 가리킨다 — 쿠커가 그 밖의 참조를
         *          쿠킹 오류로 멈춘다(`StreamingCellGrid::findCrossCellReferences`).
         */
        struct StreamingCell
        {
            StreamingCellCoord     _cell{};
            vector<GameObjectNode> _listGameObjectNode; ///< 쿠커가 메모리에서 나눈 셀의 씬 오브젝트. 쿠킹본에서 읽은 셀은 비어 있다 — 내용은 파일의 구간(`_contentOffset` · `_contentSize`)에 남는다
            vector<string>         _listDataLayer;      ///< 이 셀 조각의 데이터 레이어(비면 레이어 없는 씬 오브젝트). 언리얼 World Partition 처럼 좌표 + 레이어 집합이 런타임 셀 하나다 — 켜고 끌 때 이 조각만 오르내린다
            uint64                 _contentOffset{ 0 }; ///< 쿠킹본 안 셀 내용(씬 오브젝트 목록)의 시작 바이트(`readStreamingCellContent` 로 푼다)
            uint64                 _contentSize{ 0 };   ///< 셀 내용의 바이트 수. 0 이면 내용이 `_listGameObjectNode` 에 있다(메모리에서 나눈 문서)
            /// 이 조각의 HLOD 대리 씬 오브젝트(기본 목록 `_listGameObjectNode` 에 든 늘 올라 있는 씬 오브젝트)의 파일 id — 쿠커가 조각의 정적 메시를 인스턴스 메시로 모아 굽는다
            /// (`SceneCellSplitter::split`). 0 이면 대리가 없다(정적 메시가 없는 조각). 스트리밍은 조각이 올라 있지 않을 때만 대리를 켠다
            uint64 _hlodFileID{ 0 };
            /// 이 조각 씬 오브젝트들의 경계(셀 사각형은 넣지 않은 값) — 쿠커가 나눌 때 잰다. 크기 있는 씬 오브젝트가 없으면 빈 경계이고, 스트리밍은 셀 사각형과 합쳐 쓴다
            StreamingCellBounds _contentBounds{};
            /// 이 조각 씬 오브젝트의 파일 id(색인에 실린다). 내용을 읽지 않은 조각도 어느 id 가 내려가 있는지 알아, 지운 오브젝트를 내려간 것으로 잘못 답하지 않는다
            /// (`Scene::recordHeldFileIDs`). 메모리에서 나눈 조각은 비어 있고 바이너리 `save` 가 내용에서 센다
            vector<uint64> _listFileID{};

            /** @brief 내용이 쿠킹본의 구간에 있으면(색인만 읽은 셀) true 입니다. */
            bool hasFileContent() const { return _contentSize != 0; }
        };

        string                 _name;
        string                 _sourcePath;
        string                 _baseScenePath;      ///< 씬 상속의 부모(루트의 `_base`). 읽을 때 펼치고 저장이 차이로 쓴다(`saveDelta`). 쿠킹본은 비어 있다
        SceneSettings          _sceneSettings{};    ///< 씬 파일의 `<SceneSettings>`(필수)
        vector<GameObjectNode> _listGameObjectNode; ///< 늘 올라 있는 씬 오브젝트. 스트리밍하지 않는 씬은 모든 씬 오브젝트다
        vector<StreamingCell>  _listStreamingCell;  ///< 셀로 나눈 씬 오브젝트(쿠킹본에만, z · x 오름차순). XML 로는 쓰지 않는다
        /**
         * @brief 셀 씬 오브젝트(인스턴스 멤버 제외)의 가장 큰 파일 id 입니다 — 쿠킹본 머리에 실린다(바이너리 `save` 가 셀 내용에서 세고 바이너리 `load` 가 읽는다).
         * @details 색인만 읽은 셀은 내용을 모른다. 씬이 새 오브젝트에 줄 파일 id(`Scene::computeNextFileID`)가 내려간 셀의 씬 오브젝트와 겹치지 않게 이 값 위에서 고른다.
         *          메모리에 든 셀(쿠커가 나눈 문서 · 테스트)은 0 이어도 된다 — 스트리밍이 내용에서 다시 센다(`SceneStreamingSubsystem::Grid::begin`).
         */
        uint64 _maxCellFileID{ 0 };
        bool   _bValid{ false };

        /** @brief 빌드(Shipping/Dev)와 파일 존재 여부에 따라 알맞은 포맷(바이너리 우선)으로 로드합니다. */
        [[nodiscard]] SW_API bool load( const AssetID& assetID );
        /**
         * @brief 에셋 id 의 형식 @p format 파일을 로드합니다. OS 경로는 받지 않습니다(디스크 파일은 `loadFromFile`). JSON 씬은 없어 오류로 false 입니다.
         * @details 바이너리(SCN1)는 월드 설정 · 늘 올라 있는 씬 오브젝트 · 셀 색인(좌표 · 레이어 · 내용 구간)만 읽는다. 셀 내용은 스트리밍이 셀을 올릴 때 그 구간만
         *          비동기로 읽어 워커에서 푼다(`readStreamingCellContent`, 언리얼 World Partition 의 셀 패키지 비동기 로드).
         *          읽기 입구(`load` · `loadFromFile`)는 새 문서에 읽고 다 읽었을 때만 옮긴다. 실패하면 문서는 부르기 전 그대로다.
         */
        [[nodiscard]] SW_API bool load( const AssetID& assetID, SerializeFormat format );
        /**
         * @brief 디스크 파일에서 XML 을 로드합니다. 에셋 id 로 풀지 않고 팩을 보지 않습니다.
         * @details 소스 트리를 디스크로 훑은 쿠커 · 테스트용입니다 — OS 경로를 `load` 에 넣으면 모든 구성에서 오류로 거절합니다.
         *          게임 런타임 코드는 쓰지 않습니다.
         */
        [[nodiscard]] SW_API bool loadFromFile( const AbsolutePath& diskPath );
        /** @brief XML 을 디스크 경로에 저장합니다(`save( absPath, SerializeFormat::XML )`, 에셋 저장 계약 `AssetWriter::save` 가 부르는 이름). */
        [[nodiscard]] SW_API bool saveToFile( const AbsolutePath& absPath ) const;
        /**
         * @brief 형식 @p format 으로 디스크 경로에 저장합니다. JSON 씬은 없어 오류로 false 입니다.
         * @details XML 은 셀로 나눈 문서(쿠킹본, `_listStreamingCell`)를 쓰지 않고 false 다(셀의 씬 오브젝트를 잃는다). 바이너리(SCN1)는 월드 설정과 셀까지 쓴다.
         */
        [[nodiscard]] SW_API bool save( const AbsolutePath& absPath, SerializeFormat format ) const;
        /**
         * @brief 씬 상속 문서를 부모 @p parent 와의 차이로 저장합니다(`_baseScenePath` 가 차 있어야 합니다).
         * @param parent 같은 직렬화기로 쓴 부모입니다(`Scene::tryMakeInheritedDocuments` 가 이 문서와 짝으로 만든 것). 손으로 쓴 글과 비교하면 값이 같아도 모두 다르게 나온다(`DataInheritance::tryMakeDelta`).
         */
        [[nodiscard]] SW_API bool saveDelta( const AbsolutePath& absPath, const SceneDocument& parent ) const;
        /** @brief 쿠킹본에 실을 필요가 없는 저작 칸(앵커의 씬 경로 · `<Part>`, 멤버의 경로)을 비웁니다. 쿠커가 부릅니다. */
        SW_API void stripAuthoringInstanceData();
        /** @brief 앵커 파일 id 에서 멤버의 id 범위를 만듭니다(0 이 아니고, 같은 앵커면 늘 같다). */
        [[nodiscard]] SW_API static uint64 computeInstanceIDScope( uint64 anchorFileID );
        /**
         * @brief 안쪽 문서의 노드 @p inoutMember 를 앵커 아래 멤버로 옮깁니다. 파일 id · 글 상태 범위 · 앵커 id 를 앵커 범위(`computeInstanceIDScope`)로 XOR 하고 이름 앞에 `앵커이름/` 을 붙인다.
         * @details 씬 인스턴스 펼치기(`expandSceneInstances`)와 하위 레벨(`SceneSubLevelSubsystem::makeMemberNodes`)이 같은 규칙을 쓴다. 쿠킹 상태 범위는 쿠킹본을 받는 하위 레벨만 옮긴다.
         */
        SW_API static void rebaseMember( GameObjectNode& inoutMember, uint64 anchorFileID, string_view anchorName );
        /** @brief 앵커(씬 인스턴스 · 하위 레벨) 아래 멤버의 씬 안 이름 `앵커이름/멤버이름` 을 @p outName 에 씁니다(비우고 채운다). */
        SW_API static void makeInstanceMemberName( string& outName, string_view anchorName, string_view memberName );
        /**
         * @brief 멤버 경로(`_instancePartPath`)를 맨 위 앵커의 파일 id 와 그 안의 경로로 가릅니다.
         * @return 앵커와 경로로 갈리지 않으면 false 입니다.
         */
        [[nodiscard]] SW_API static bool splitInstancePartPath( string_view partPath, uint64& outAnchorFileID, string_view& outRelativePath );
        /**
         * @brief 쿠킹본에서 셀 하나의 구간(@p pData, @p size — `StreamingCell::_contentOffset` · `_contentSize`)을 씬 오브젝트 목록으로 풉니다. 문서를 건드리지 않아 워커에서 부릅니다.
         * @return 구간이 씬 오브젝트 목록으로 읽히지 않으면(잘림 · 손상) 오류를 남기고 false 입니다. @p sourcePath 는 로그용입니다.
         */
        [[nodiscard]] SW_API static bool readStreamingCellContent( const uint8* pData, uint64 size, vector<GameObjectNode>& outListNode, string_view sourcePath );
        /**
         * @brief 세이브 씬 오브젝트 목록을 길이가 붙은 구간 하나로 씁니다 · 읽습니다(`writeSavedNodes` · `readSavedNodes`). 세이브 몫의 `serializeState` 가 칸 하나로 부른다.
         * @details 읽다 어긋나거나 쓰지 못하면(`writeSavedNodes` 가 false) @p io 를 실패로 남긴다. 인자는 `readSavedNodes` 와 같다.
         */
        SW_API static void serializeSavedNodes( StateIO& io, vector<GameObjectNode>& inoutListNode, string_view sourcePath, uint64 wideFileID = 0 );
        /** @brief 씬 오브젝트 목록에서 인스턴스 멤버(넓은 평평한 id)를 뺀 가장 큰 파일 id 입니다(없으면 0). 셀 머리 값(`_maxCellFileID`)과 씬의 다음 파일 id 가 같은 규칙으로 센다. */
        [[nodiscard]] SW_API static uint64 computeMaxFileID( const vector<GameObjectNode>& listNode );
        /** @brief 셀까지 메모리에 든 씬 오브젝트 수입니다(색인만 읽은 셀의 씬 오브젝트는 세지 않는다). */
        SW_API size_t computeTotalGameObjectCount() const;
        /** @brief 데이터 레이어를 선언했거나 레이어에 붙은 씬 오브젝트 · 셀이 있으면 true 입니다. 그런 씬은 하위 레벨로 더하지 못합니다(레이어 상태를 들 곳이 없다 — `SceneSubLevelSubsystem`). */
        [[nodiscard]] SW_API bool usesDataLayers() const;

    private:
        struct FileFormat; ///< `load` · `save` 가 받는 형식마다 읽기 · 쓰기 줄(.cpp). 받는 형식을 더하면 그 표에 한 줄을 더한다

        /** @brief 에셋 id 의 XML 을 읽습니다(`load` 의 `XML`). */
        [[nodiscard]] bool readXMLAsset( const AssetID& assetID );
        /** @brief 에셋 id 의 쿠킹본을 읽습니다(`load` 의 `Binary`). */
        [[nodiscard]] bool readBinaryAsset( const AssetID& assetID );
        /**
         * @brief XML 읽기 입구 둘(`load` · `loadFromFile`)이 읽은 문서를 풉니다.
         * @details 에셋 id 와 디스크 경로는 입구가 형식으로 갈라 읽는다 — 안쪽이 열거형으로 고르면 같은 글이 어느 쪽으로도 흘러간다. 기본값 문서(`StagedRead` 의 새 값)에서 돈다.
         */
        [[nodiscard]] bool readXMLSource( XMLDocument& doc, bool bRead, const AssetReadOrigin& origin, const string& flattenedBaseID, ScopedAssetLoad& loadScope, vector<string>& inoutListChain );
        /** @brief 바이너리 `load` 의 본문입니다. 기본값 문서(`StagedRead` 의 새 값)에서 돈다. */
        [[nodiscard]] bool readBinary( const AssetID& assetID );
        /** @brief 바이너리 `save` 의 본문입니다. */
        [[nodiscard]] bool writeBinary( const AbsolutePath& absPath ) const;
        /** @brief XML `save` 의 본문입니다. */
        [[nodiscard]] bool writeXMLSource( const AbsolutePath& absPath ) const;
        /** @brief 에셋 id 의 XML 을 읽습니다. @p inoutListChain 은 지금 펼치는 씬 사슬입니다(자기 포함 · 깊이 검사). */
        [[nodiscard]] bool loadChained( const AssetID& assetID, vector<string>& inoutListChain );
        /** @brief 씬 인스턴스 앵커마다 넣은 씬의 씬 오브젝트를 앵커 뒤에 펼칩니다(런타임은 이 평평한 목록만 본다). 없는 씬 · 자기 포함 · 겹친 id 는 오류입니다. */
        [[nodiscard]] bool expandSceneInstances( string_view sourceName, vector<string>& inoutListChain );
        /**
         * @brief 문서를 XML 로 만듭니다. 읽는 쪽이 받지 않는 모양이면 오류를 남기고 false 입니다.
         * @param fieldWrite `OmitDefaults` 면 월드 설정과 씬 오브젝트 상태에서 형식 기본값과 같은 칸을 뺍니다. 부모와 견주는 글은 `WriteAll` 입니다.
         */
        [[nodiscard]] bool writeXMLDocument( XMLDocument& outDoc, AssetFieldWrite fieldWrite ) const;
        /** @brief 씬 오브젝트 목록을 셀 내용 형식으로 씁니다(`readStreamingCellContent` 의 짝 — 비우고 채운다). 읽을 목적(`_statePurpose`)은 쓰지 않습니다. 한도를 넘으면 오류를 남기고 false 이며 @p outBytes 는 비어 있습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        SW_API static bool writeStreamingCellContent( const vector<GameObjectNode>& listNode, vector<uint8>& outBytes );
        /**
         * @brief 세이브에 싣는 씬 오브젝트 목록을 @p arch 에 덧붙입니다 — 셀 내용 형식에 씬 오브젝트마다 런타임 칸(읽을 목적 `_statePurpose` · 쿠킹 상태 범위 · 월드 원점 · 컴포넌트 상태)을 더한다. 떠 둔 상태(스냅숏)와 문서 내용(저작)이 섞여도 제 목적으로 읽힌다.
         * @details 스트리밍 셀(`SceneStreamingSubsystem::Grid::captureSaveState`)과 데이터 레이어 묶음(`SceneDataLayerSubsystem::captureSaveState`)이 같은 형식을 쓴다.
         * @return 상태를 잃은 노드(`_bStateLost`)가 있거나 길이 한도를 넘어 아카이브가 오류면 오류를 남기고 false 입니다 — 부르는 쪽은 @p arch 를 버린다(잘린 목록 · 상태가 빠진 노드를 세이브에 싣지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        SW_API static bool writeSavedNodes( const vector<GameObjectNode>& listNode, Archive& arch );
        /**
         * @brief `writeSavedNodes` 의 짝입니다. 잘렸거나 목적 수 · 값이 틀리면 오류를 남기고 false 입니다(@p sourcePath 는 로그용).
         * @param wideFileID 파일 id 상한(`kMaxLocalFileID`)을 보지 않는 넓은 id 하나입니다 — 하위 레벨 세이브의 앵커(`SceneSubLevelSubsystem::computeAnchorFileID`). 0 이면 없다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        SW_API static bool readSavedNodes( const uint8* pData, uint64 size, vector<GameObjectNode>& outListNode, string_view sourcePath, uint64 wideFileID = 0 );
    };

} // namespace sw
