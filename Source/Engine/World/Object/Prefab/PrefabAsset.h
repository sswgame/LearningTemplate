/**
 * @file PrefabAsset.h
 * @brief 프리팹 에셋입니다(GameObject 템플릿) — 형식 둘(저작 XML · PFB2 바이너리)의 읽기 · 쓰기와 중첩 · 변형 표현.
 * @details 로드 캐시와 스폰은 `PrefabCache.h` 다(언리얼이 에셋 직렬화와 `SpawnActor` 를 가르는 나눔).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 프리팹 루트(`<Prefab formatVersion _base name>`)의 칸입니다. `formatVersion` 은 에셋 형식이 읽는다.
     * @details `_base` 는 변형이 가리키는 부모의 참조 글이다(`DataInheritance::resolveBaseText`). 쓰는 쪽은 속성 차례를 지키려고 `_base` 를 직접 적고 이 칸을 비워 둔다.
     */
    REFLECT()
    struct SW_API PrefabRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY( Name = "_base" )
        string _base{};
    };

    struct ObjectIdentity;

    class ScopedAssetLoad;
    class AssetReadOrigin;
    class GameObject;
    class GameObjectManager;
    class PrefabCache;
    class XMLDocument;

    /**
     * @struct PrefabInstanceNode
     * @brief 프리팹 안에 놓인 다른 프리팹의 인스턴스 하나입니다(중첩 프리팹). 스폰하면 자식 오브젝트 하나가 되어 부모 오브젝트의 컴포넌트에 붙습니다.
     * @details 유니티 Nested Prefab 과 같은 모델이다. 원본 경로와 원본과 다른 점(`PrefabOverrides` 형식)만 적으므로 원본을 고치면 다음 스폰부터
     *          모든 상위 프리팹에 퍼진다. 쿠킹본은 오버라이드를 얹은 최종 상태(`_resolvedStateXML`)를 싣고 원본을 읽지 않는다(`PrefabCache::flattenNestedInstances`).
     */
    struct SW_API PrefabInstanceNode
    {
        string _name;             ///< 스폰한 오브젝트의 이름. 비면 원본 프리팹의 이름
        string _prefabPath;       ///< 원본 프리팹 경로
        string _attachKey;        ///< 부모 오브젝트에서 붙을 씬 컴포넌트의 지역 id 키(`#<16진>`, `ComponentStableKey`). 비면 부모의 primary 씬 컴포넌트
        string _overrideXML;      ///< 원본과 다른 점(`<PrefabOverrides>`). 비면 원본 그대로
        string _resolvedStateXML; ///< 쿠킹본만: 오버라이드를 얹은 최종 오브젝트 상태. 있으면 원본을 읽지 않고, 원본의 중첩 인스턴스는 뒤 노드로 펼쳐져 있다
        string _partPath;         ///< 쿠킹본만: 펼치기 전 이 노드의 부품 경로(`2/0`, `PrefabPartOverride`). 저작본 노드의 경로는 목록 인덱스다
        /** @brief 부모가 없는 노드(이 프리팹의 루트 오브젝트에 붙는다)의 `_parentIndex` 입니다. */
        static constexpr int32 kRootParent = -1;

        int32  _parentIndex{ kRootParent }; ///< 부모 노드의 목록 인덱스(자기보다 앞). `kRootParent` 면 이 프리팹의 루트 오브젝트
        uint64 _localID{ 0 };               ///< 고정 지역 id(감사 A-2). 부품 키가 이것이다 — 앞 노드를 지우거나 끼워도 바깥 덮어쓰기가 같은 부품을 가리킨다. 읽은 노드는 늘 적혀 있다(없으면 로드 오류)

        /** @brief 쿠킹본 형식(펼친 상태)이면 true 입니다. */
        bool isResolved() const { return _resolvedStateXML.empty() == false; }
        /** @brief 앞 노드에 붙으면 true, 이 프리팹의 루트 오브젝트에 붙으면(`kRootParent`) false 입니다. */
        bool hasParentNode() const { return _parentIndex != kRootParent; }
        /** @brief 이 노드가 스폰한 부품의 키입니다(`PrefabNestedPart::_partKey`) — 펼친 노드는 `_partPath`, 저작본 노드는 지역 id 키(`#<16진>`)입니다. */
        string makePartKey() const;
    };

    /// @brief 프리팹 에셋입니다(루트 GameObject 상태 템플릿과 그 안에 놓인 중첩 프리팹 인스턴스).
    REFLECT( DevReflect )
    class SW_API PrefabAsset
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 프리팹 에셋 종류입니다 — 정의는 한 곳(`PrefabAssetType.h`). */
        static constexpr const AssetTypeDesc& kAssetType = PrefabAssetType::kAssetType;
        /**
         * @brief 쿠킹본의 머리 형식입니다. 상태 뒤에 중첩 인스턴스 노드(부품 경로 `_partPath` · 고정 지역 id `_localID` — 감사 A-2)가 붙는다.
         * @details 다른 판은 읽지 않는다(쿠킹본은 다시 쿠킹한다). 쿠킹 키(`CookReflectionDigest`)가 판을 읽으므로 배치를 바꾸고 판을 올리면 옛 쿠킹본을 다시 쓰지 않는다.
         *          판 1: 상태의 컴포넌트 핸들이 키 해시 뒤에 지역 id 를 싣는다(`ObjectStateSerializer`).
         */
        static constexpr FormatDesc kBinFormat{ "SWPF", 1 };

        /** @brief 로드하지 않은 빈 프리팹으로 만듭니다. */
        PrefabAsset();

        /**
         * @brief 형식 @p format 의 프리팹 파일을 로드합니다. 각 형식은 `save` 가 쓰는 형태 하나만 받습니다.
         * @details XML 은 `<Prefab formatVersion="0" name="..."><GameObject …/><PrefabInstance …/></Prefab>` 이고, 중첩 인스턴스 `<PrefabInstance name prefab attach>` 안에
         *          `<PrefabOverrides>` 와 그 인스턴스에 붙는 `<PrefabInstance>` 를 둔다. 저작 형식은 XML 하나다(JSON 파일은 오류).
         *          `Binary` 는 쿠킹본(PFB2)이고 다른 버전의 쿠킹본은 거절한다(다시 쿠킹한다).
         */
        [[nodiscard]] bool load( const AssetID& assetID, SerializeFormat format );
        /** @brief 저작 원본(XML, GUID 참조 포함)을 읽습니다. 변형의 부모는 @p pBaseCache 가 있으면 그 캐시로, 없으면 디스크에서 바로 읽습니다. */
        [[nodiscard]] bool loadFromSourceFile( const AssetID& assetID, PrefabCache* pBaseCache = nullptr );
        /**
         * @brief 디스크 파일에서 프리팹 원본을 로드합니다(`.prefab.xml`). 에셋 id 로 풀지 않고 팩을 보지 않습니다.
         * @details 소스 트리를 디스크로 훑은 쿠커 · 테스트용입니다 — 콘텐츠 루트 안 절대 경로를 `load` 에 넣으면 팩 전용 구성이 거절합니다.
         *          게임 런타임 코드는 쓰지 않습니다.
         */
        [[nodiscard]] bool loadFromFile( const AbsolutePath& diskPath );
        /**
         * @brief 형식 @p format 으로 저장합니다. XML 은 쿠킹본 형식(펼친 중첩 인스턴스)을 저작 파일로 쓸 수 없어 false 이고, JSON 은 프리팹 파일 형식이 아니라 false 입니다.
         * @details XML 은 `<Prefab formatVersion="0" name="...">` 다. 형식 기본값과 같은 칸은 쓰지 않고
         *          (`PrefabOverrides::omitDefaultValues`), 변형(`getBasePath` 가 있음)은 부모와 다른 점만 `<PrefabOverrides>` 로 쓴다.
         *          `Binary` 는 Shipping 쿠킹용 PFB2 다(magic + version + name + 상태 데이터 + 중첩 인스턴스 노드).
         */
        [[nodiscard]] bool save( const AbsolutePath& absPath, SerializeFormat format ) const;
        /**
         * @brief 저작 원본 경로(`.prefab.xml`)에 저장합니다. 프리팹 원본 경로가 아니면 쓰지 않고 false 입니다.
         * @details 에디터가 프리팹을 쓰는 경로(Apply to Prefab, 격리 편집 저장)는 이 함수만 쓴다. 로더와 쿠커와 같은 규칙이다.
         */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /**
         * @brief GameObject 상태에서 프리팹을 채웁니다. 그 오브젝트가 스폰한 중첩 프리팹 부품(`PrefabInstanceRegistrySubsystem`)은 중첩 인스턴스 노드가 됩니다.
         * @details 부품마다 원본 프리팹과 다른 점을 오버라이드로 적는다(에디터의 Apply to Prefab 이 부품의 수정을 바깥 프리팹에 쓰는 경로). 부품이 아닌
         *          자식 오브젝트는 프리팹에 실리지 않는다 — 프리팹은 루트 오브젝트 하나와 중첩 인스턴스로만 이뤄진다.
         * @param pNestedPrefabs 부품의 원본 프리팹을 읽을 캐시입니다. nullptr 이면 엔진의 프리팹 캐시이고, 엔진이 없으면 부품을 싣지 못하고 경고합니다.
         */
        void setFromGameObject( const GameObject* pGameObject, PrefabCache* pNestedPrefabs = nullptr );

        /** @brief 프리팹 이름을 반환합니다. */
        const string& getName() const { return _name; }
        /**
         * @brief 이 프리팹이 변형이면 부모 프리팹 경로(파일의 `_base`)입니다. 아니면 빈 글입니다. 쿠킹본은 펼쳐져 있어 늘 빈 글입니다.
         * @details 변형은 유니티 Prefab Variant 와 같은 모델이다. 파일은 부모 경로와 다른 점(`<PrefabOverrides>`, 씬 인스턴스와 같은 형식)만 적고, 읽으면 `getStateData` · 중첩 인스턴스는 부모를 합친 값이다 —
         *          스폰 · 씬 복원 · 쿠킹은 변형인지 모른다. 부모를 고치면 적지 않은 칸이 따라간다. 변형은 물려받은 중첩 인스턴스를 지울 수 없다(유니티도 같다).
         */
        const string& getBasePath() const { return _basePath; }
        /** @brief 저장을 변형으로 할지 정합니다(에디터가 `setFromGameObject` 뒤에 파일의 부모를 되돌려 놓는다 — `DataInheritance::findBasePath`). */
        void setBasePath( string_view basePath ) { _basePath = string{ basePath }; }
        /** @brief 이름과 루트 상태 글을 바꿉니다. 중첩 인스턴스는 그대로다(저장이 기본값을 뺀 글이 같게 읽히는지 맞대기, 쿠킹 변환이 고친 루트 쓰기). 상태가 비면 false 입니다. */
        [[nodiscard]] bool setNameAndState( string_view name, string_view stateXML );
        /** @brief 변형 파일이 적은 다른 점입니다(`PrefabCache::loadFieldOrigin`). 변형이 아니면 빈 글입니다. */
        const string& getVariantOverrides() const { return _variantOverrideXML; }
        /** @brief 변형 사슬이 물려받은 중첩 부품에 덮어쓴 것입니다(`<Part>`, 경로는 이 프리팹 루트에서). 스폰과 펼치기가 노드 위에 얹습니다. */
        const vector<PrefabPartOverride>& getVariantPartOverrides() const { return _listVariantPart; }
        /** @brief 루트 오브젝트의 상태 XML 을 반환합니다. 저작본도 쿠킹본도 이 글 하나이고, 오버라이드는 칸 이름으로 이 위에 얹힙니다(원형에 없는 칸은 더해진다). */
        const string& getStateData() const { return _stateData; }
        /**
         * @brief 프리팹 상태를 오브젝트에 읽어 넣습니다. 오브젝트의 컴포넌트는 모두 다시 만들어집니다(오브젝트는 매니저에 속해야 합니다).
         * @details 스폰, 되돌리기, 오버라이드 비교(CDO)가 모두 이 함수를 쓴다.
         *          다른 오브젝트로의 부착은 읽지 않는다. 프리팹 루트에는 부모가 없다(본문에 남아 있어도 읽지 않는다).
         * @param pIdentity 있으면 다시 만드는 컴포넌트가 그 id 를 되찾습니다(되돌리기에서 인스턴스의 컴포넌트를 가리키던 핸들이 이어집니다).
         */
        [[nodiscard]] bool applyStateTo( GameObject* pTarget, const ObjectIdentity* pIdentity = nullptr ) const;
        /**
         * @brief 스폰 원형(이진 본문)으로 루트 상태를 오브젝트에 읽어 넣습니다. 캐시(`PrefabCache`)가 로드에서 원형을 지은 자산만 되고, 아니면 오류와 함께 false 입니다.
         * @details 스폰마다 상태 XML 을 파싱하지 않는다 — 언리얼이 아키타입에서 프로퍼티를 복사하고 Godot PackedScene 이 색인 + Variant 배열을 쓰는 자리다.
         *          원형은 로드 때 상태 글을 씬 밖 오브젝트에 한 번 읽어 바이너리로 쓴 것이고, 읽는 문맥은 `applyStateTo` 와 같다(저작 목적, 바깥 부모 없음).
         */
        [[nodiscard]] bool applySpawnTemplateTo( GameObject* pTarget ) const;
        /** @brief 펼친 중첩 노드 @p nodeIndex 의 스폰 원형으로 읽습니다. 원형이 없는 노드(저작본 노드, 캐시가 읽거나 펼치지 않은 자산, 펼친 뒤 고친 자산)면 오류와 함께 false 입니다. */
        [[nodiscard]] bool applyNestedSpawnTemplateTo( GameObject* pTarget, size_t nodeIndex ) const;
        /**
         * @brief 프리팹의 기준 상태(원형 — 언리얼 CDO 자리)를 오브젝트 상태 XML 로 만듭니다.
         * @details 프리팹을 씬 밖 임시 매니저의 오브젝트에 읽어 다시 씁니다 — 저장된 본문(손으로 쓴 XML · 쿠킹본)과 무관하게 같은 글이 나오고,
         *          프리팹 본문에 남은 다른 오브젝트로의 부착 · 핸들은 적지 않습니다. 읽지 못하면 false 입니다.
         */
        [[nodiscard]] bool tryMakeBaseState( string& outStateXML ) const;
        /**
         * @brief `load` 가 읽은 저작 원본 바이트의 해시입니다(`ContentHash::computeBytesHash`). 쿠킹본 · 디스크 경로로 읽은 것 · 오브젝트에서 채운 것은 0 입니다.
         * @details 인스턴스가 어느 판에서 나왔는지를 이 값으로 든다(`Scene::PlacedPrefab` · `PrefabNestedPart`). 변형의 부모가 바뀐 것은 세지 않는다 — 이 프리팹의 파일은 그대로다.
         */
        uint64 getSourceHash() const { return _sourceHash; }
        /** @brief 로드에 성공했으면 true 입니다. */
        bool isValid() const { return _bValid == SW_TRUE; }
        /**
         * @brief 이 프리팹이 글에 적은 다른 프리팹 경로를 수집합니다(비우고 채우며, 같은 경로는 한 번). 에디터가 쓴다.
         * @details 중첩 인스턴스의 원본(펼친 쿠킹본은 원본을 읽지 않으므로 빠진다)과, 상태 · 오버라이드 · 펼친 상태 안에 적힌 `.prefab` 참조(`guid:` 포함 —
         *          런타임에 스폰하는 프로퍼티)다. 미리 읽기는 이 함수가 아니라 `getSpawnAssetPaths` 를 쓴다.
         */
        void collectReferencedPrefabPaths( vector<string>& outListPath ) const;
        /**
         * @brief 이 프리팹을 스폰하면 게임 스레드가 그 자리에서 읽는 에셋 경로입니다 — 다른 프리팹과 공유 에셋(뼈대 · 효과 · 파괴 데이터 …). 오름차순, 중복 없음.
         * @details 스폰 원형을 지을 때 그 컴포넌트의 경로 칸에서, 원형에 합쳐지지 않는 덮어쓴 값(중첩 노드 · 변형의 `<Part>`)은 글에서 모은다(캐시가 읽은 자산만 찬다).
         *          메시 · 머티리얼 · 텍스처는 스폰이 비동기로 요청하므로 담지 않는다.
         */
        const vector<string>& getSpawnAssetPaths() const { return _listSpawnAssetPath; }
        /** @brief 오브젝트 상태나 덮어쓰기의 글 @p stateXML 에서 `getSpawnAssetPaths` 와 같은 종류의 경로를 찾아 @p inoutListPath 끝에 덧붙입니다. 오브젝트를 짓지 않아 워커에서도 부릅니다. */
        static void appendStateAssetPaths( string_view stateXML, vector<string>& inoutListPath );

        /** @brief 이 프리팹 안에 놓인 다른 프리팹의 인스턴스입니다. 부모 노드가 자식 노드보다 앞에 옵니다. */
        const vector<PrefabInstanceNode>& getNestedInstances() const { return _listNestedInstance; }
        /**
         * @brief 중첩 인스턴스를 바꿉니다. 부모 인덱스가 자기보다 앞이 아니거나 원본 경로도 펼친 상태도 없는 노드가 있으면 바꾸지 않고 false 입니다.
         * @details 저작 형식(원본 경로 + 오버라이드)과 쿠킹본 형식(펼친 상태)을 섞을 수 있다. 펼친 노드는 원본의 중첩 인스턴스를 뒤 노드로 이미 가지고 있다.
         */
        [[nodiscard]] bool setNestedInstances( vector<PrefabInstanceNode> listNode );
        /** @brief 원본 경로를 둔(저작본 형식) 중첩 인스턴스가 하나라도 있으면 true 입니다. 이런 프리팹은 로드가 원본을 읽어 순환을 본다. */
        bool hasSourceNestedInstances() const;

    private:
        friend class PrefabCache; // 스폰 원형은 캐시만 짓는다(`createSpawnTemplate`, 로드 · 펼치기 끝). 그 뒤 상태를 바꾸는 setter 는 원형을 버린다(`discardSpawnTemplate`)

        /**
         * @brief 스폰 원형을 짓습니다 — 루트 상태와 펼친 중첩 노드의 상태 글을 노드마다 한 번 읽어 바이너리로 둡니다. 상태를 읽지 못하면 오류를 남기고 false 입니다.
         * @details 저작본 노드(원본 경로 + 오버라이드)는 짓지 않는다. 원본을 고치면 다음 스폰부터 퍼져야 해서(`PrefabCache::reload`) 스폰 때 원본과 합친다.
         */
        [[nodiscard]] bool createSpawnTemplate();
        /** @brief 스폰 원형을 버립니다. 상태 · 중첩 노드를 바꾸는 쪽이 부른다(낡은 원형으로 스폰하지 않고 원형 없음 오류로 멈춘다). */
        void discardSpawnTemplate();

        struct FileFormat; ///< `load` · `save` 가 받는 형식마다 읽기 · 쓰기 줄(.cpp). 받는 형식을 더하면 그 표에 한 줄을 더한다

        /** @brief 에셋 id 의 XML 원본을 읽습니다(`load` 의 `XML`). */
        [[nodiscard]] bool readXMLAsset( const AssetID& assetID );
        /**
         * @brief XML 원본 읽기 입구 둘(`load` · `loadFromFile`)이 읽은 문서를 풉니다.
         * @details 에셋 id 와 디스크 경로는 입구가 형식으로 갈라 읽는다 — 안쪽이 열거형으로 고르면 같은 `string_view` 가 어느 쪽으로도 흘러간다.
         * @param bRead 입구의 읽기 결과입니다. @param origin 읽은 자리입니다(로그 이름 · 프리팹 이름). @param pBaseCache 변형의 부모를 읽을 캐시입니다(없으면 nullptr).
         */
        [[nodiscard]] bool readXMLSource( XMLDocument& doc, bool bRead, const AssetReadOrigin& origin, ScopedAssetLoad& loadScope, PrefabCache* pBaseCache );
        /** @brief 쿠킹본(PFB2)을 읽습니다(`load` 의 `Binary`). */
        [[nodiscard]] bool readCookedBinary( const AssetID& assetID );
        /** @brief XML 원본을 씁니다(`save` 의 `XML`). */
        [[nodiscard]] bool writeXMLSource( const AbsolutePath& absPath ) const;
        /** @brief 쿠킹본(PFB2)을 씁니다(`save` 의 `Binary`). */
        [[nodiscard]] bool writeCookedBinary( const AbsolutePath& absPath ) const;

        /**
         * @brief 변형을 읽습니다 — 부모를 읽어 @p overrideXML 을 얹은 상태와 부모 노드 + @p listOwnNode 를 이 자산에 채웁니다. 순환 · 없는 부모 · 없는 대상 · 깊이 초과는 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool resolveVariant( string_view basePath, string_view overrideXML, vector<PrefabInstanceNode> listOwnNode, string_view sourceName, PrefabCache* pBaseCache );
        /** @brief 변형을 파일에 쓸 값을 만듭니다 — 부모와 다른 점과 물려받지 않은 노드입니다. 부모를 읽지 못하거나 물려받은 노드를 지웠거나 옮겼으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryMakeVariantFileProperties( string& outOverrideXML, vector<PrefabInstanceNode>& outListOwnNode ) const;
        /** @brief 펼친(쿠킹본 형식) 중첩 인스턴스가 하나라도 있으면 true 입니다. 이런 프리팹은 저작 파일로 쓸 수 없습니다. */
        bool hasResolvedNestedInstances() const;
        /** @brief @p path 의 파일 형식입니다(접미사 칸). 프리팹 접미사가 아니면 비어 있습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<SerializeFormat> findFileFormat( string_view path );

    private:
        string                     _name;
        string                     _stateData;
        string                     _basePath;           ///< 변형의 부모 프리팹 경로(`getBasePath`)
        string                     _variantOverrideXML; ///< 변형 파일이 적은 다른 점(`getVariantOverrides`)
        vector<PrefabInstanceNode> _listNestedInstance;
        vector<PrefabPartOverride> _listVariantPart;         ///< 변형 사슬이 물려받은 부품에 덮어쓴 것(`getVariantPartOverrides`)
        vector<uint8>              _spawnTemplate;           ///< 루트 상태의 스폰 원형(`createSpawnTemplate`). 캐시 밖 자산과 상태가 빈 자산은 비어 있다
        vector<vector<uint8>>      _listNestedSpawnTemplate; ///< 중첩 노드마다의 스폰 원형(`_listNestedInstance` 와 같은 순서). 펼친 노드만 찬다
        vector<string>             _listSpawnAssetPath;      ///< `getSpawnAssetPaths`(원형과 함께 짓고 버린다)
        uint64                     _sourceHash;              ///< `getSourceHash`
        uint32                     _variantDepth;            ///< 위로 쌓인 변형 부모 수(변형이 아니면 0). 캐시에 든 부모는 사슬을 다시 걷지 않아 깊이 상한을 이 값으로 본다
        // `_bValid` 라는 이름은 이 저장소에서 두 가지다. 여기와 `RenderFramePacket` 은
        // `uint8 : 1` 비트필드이고, `SceneDocument` 는 진짜 `bool` 이다.
        // `Style/BitfieldBoolean` 린트는 이름으로만 판정하므로 그런 이름은 일부러 건너뛴다
        // (오탐보다 누락이 낫다는 판단). 그래서 여기서는 `SW_TRUE`/`SW_FALSE` 를 손으로 지킨다.
        uint8                  _bValid   : 1;
        [[maybe_unused]] uint8 _reserved : 7;
    };

    class PrefabLoadOperation;

    /** @brief 프리팹 로드 핸들입니다. 핸들이 살아 있는 동안 프리팹도 살아 있습니다(캐시가 버려도 — 다시 읽기 · `clear`). 로드 작업은 `PrefabCache.h` 에 있습니다. */
    using PrefabHandle = AssetHandle<PrefabLoadOperation>;

    /** @brief `AssetRef<PrefabAsset>` 은 프리팹 캐시로 간다(스폰이 캐시에 묶여 있어 공유 캐시와 합치지 않았다). */
    template <>
    struct SW_API AssetRefCache<PrefabAsset>
    {
        static shared_ptr<const PrefabAsset> load( string_view path );
        static PrefabHandle                  request( string_view path );
    };

    /**
     * @brief 중첩 프리팹(`<PrefabInstance name prefab attach>`)의 칸입니다. 덮어쓰기와 그 노드에 붙는 노드는 자식 원소다.
     * @details `PrefabAsset` 뒤에 두는 까닭: `AssetRef<PrefabAsset>` 칸을 만드는 암시 생성자가 `PrefabAsset` 을 완전한 형식으로 요구한다(내보내는 구조체는 정의 자리에서 만들어진다).
     */
    REFLECT()
    struct SW_API PrefabInstanceParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        /** @brief 원본 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). 경로 글 칸이었을 때는 다른 칸의 `AssetRef<PrefabAsset>` `_prefab` 과 이름이 같아 GUID 이전 도구가 칸 꼴을 가르지 못했다. */
        PROPERTY()
        AssetRef<PrefabAsset> _prefab;
        PROPERTY()
        string _attach{};
        /** @brief 노드의 고정 지역 id 키(`#<16진>`, `ComponentStableKey::formatKey`)입니다 — 바깥 덮어쓰기의 부품 경로(`<Part path>`)가 이것을 가리킨다(감사 A-2). 비면 옛 노드(목록 인덱스). */
        PROPERTY()
        string _localID{};
    };
} // namespace sw
