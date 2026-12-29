/**
 * @file SceneCookProcessor.h
 * @brief 쿠킹이 산 오브젝트에 거는 변환과 그 곁 출력(쿠킹본마다 파일 하나)의 등록 목록, 그리고 씬 · 프리팹에서 변환 대상 오브젝트를 모으는 길입니다. 개발 전용 소스라 배포 구성은 짓지 않는다.
 * @details 쿠커(DevTools)는 GameFramework 를 볼 수 없고 GameFramework 의 개발 모듈(GameFrameworkDev)은 DevTools 를 볼 수 없다. 둘 다 링크하는 Engine 개발 라이브러리(EngineDev)에 표와 모으기를 둔다.
 *          변환 하나는 두 함수다. 오브젝트 고치기(`_pTransform`)는 씬 쿠킹이 문서를 지은 뒤 · 씬 오브젝트 상태를 바이너리로 굽기 전에, 프리팹 쿠킹이 중첩 인스턴스를 펼친 뒤에 돈다.
 *          산 오브젝트를 보므로 프리팹 인스턴스 · 중첩 씬 멤버도 문서 글과 같은 길로 잡힌다. 곁 출력 쓰기(`_pWrite`)는 쿠킹본마다 따로 도는 작업 하나(쿠킹 기록은 작업 하나에 출력 하나)이고,
 *          같은 모으기로 같은 오브젝트를 받는다. 두 함수는 출력 id 와 오브젝트 키로만 만난다(HLOD 메시 쿠커와 같은 꼴). 언리얼 쿠커의 `PreSave` 에서 에디터 전용 액터를 런타임 형으로 바꾸는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Content/CookJob.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PrefabAsset;
    class Scene;

    struct SceneDocument;

    enum class RenderPipelineFeature : uint8;

    /** @brief 오브젝트 고치기의 결과입니다. */
    ENUM()
    enum class SceneCookProcessorResult : uint8
    {
        Unchanged, ///< 이 오브젝트에는 바꿀 것이 없다
        Changed,   ///< 바꿨다(프리팹 부품은 바뀐 것만 상태 글을 다시 쓴다)
        Failed,    ///< 바꾸지 못했다(이유는 변환이 오류로 남긴다). 쿠킹이 실패한다
    };

    /** @brief 쿠킹이 상태를 굽는 산 오브젝트 하나와 그 키입니다. 씬은 씬 오브젝트 파일 id, 프리팹은 부품 번호(루트 0, 펼친 노드 i 는 i + 1)다. */
    struct SceneCookObject
    {
        GameObject* _pObject{ nullptr };
        uint64      _key{ 0 };
    };

    /**
     * @brief 쿠킹 변환 하나와, 올라온 변환 목록(static)입니다. 항목은 올린 모듈이 소유합니다.
     * @details 목록은 쿠킹 스레드 · 모듈 로더에서 부른다. 쿠커는 올린 순서가 아니라 이름 순으로 돌린다(쿠킹 결과가 모듈 로드 순서에 달리지 않게).
     */
    struct SW_DEV_ENGINE_API SceneCookProcessor
    {
        /** @brief 오브젝트 @p object(키 @p key)를 고칩니다. 곁 출력을 가리킬 때는 @p outputID(쿠킹 폴더 기준)를 적는다. */
        using TransformFunction = SceneCookProcessorResult ( * )( GameObject& object, uint64 key, string_view outputID );
        /** @brief 쿠킹본 하나의 대상 오브젝트 @p listObject 로 곁 출력을 @p outputPath 에 씁니다. 바꿀 것이 없으면 `Skipped` 다. */
        using WriteFunction = CookOutputResult ( * )( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath );

        CookerID          _cooker{};          ///< 곁 출력 작업의 쿠커. 곁 출력 작업의 설정 해시는 리플렉션 지문이다(고칠 칸의 배치가 타입 표에서 온다)
        string            _name;              ///< 표의 이름(`CookCodeDigest::getName( _cooker )`) — 이름 순으로 돌고 이름으로 찾는다
        string            _outputSuffix;      ///< 쿠킹본(`<x>.scene.bin` · `<x>.prefab.bin`) 옆 곁 출력의 꼬리. `.bin` 을 이것으로 바꾼다(예: `.road.mesh`)
        string            _componentTypeName; ///< 변환이 보는 컴포넌트 타입 이름. 펼친 프리팹의 어느 부품 상태 글에도 이 이름이 없으면 그 프리팹을 짓지 않는다
        TransformFunction _pTransform{ nullptr };
        WriteFunction     _pWrite{ nullptr };

        /** @brief 쿠킹본 경로 @p cookedPath(`*.bin`) 옆 이 변환의 곁 출력 id 입니다. 씬과 프리팹이 같은 이름이어도 겹치지 않게 `.scene` · `.prefab` 은 남긴다. 쿠킹본 경로가 아니면 빈 글입니다. */
        string makeOutputID( string_view cookedPath ) const;

        /** @brief 문서 @p doc 를 지은 씬 @p scene 에서 쿠킹이 상태를 굽는 씬 오브젝트(상태 글이 있는 씬 오브젝트)의 오브젝트를 파일 id 키로 모읍니다. */
        static void collectGameObjects( Scene& scene, const SceneDocument& doc, vector<SceneCookObject>& outListObject );
        /**
         * @brief 펼친 프리팹 @p asset 을 실행 때 스폰과 같은 길로 @p scene 에 통째로 짓고(루트 상태, 중첩 노드는 부모 부품의 붙는 자리에 스폰) 부품을 부품 번호 키로 모읍니다.
         * @details `collectGameObjects` 의 짝이다. 변환(`applyToObjects`)과 곁 출력(`_pWrite`)은 씬과 프리팹이 같은 함수를 쓰고 모으기만 다르다.
         *          부품끼리의 자리가 실행 때와 같아 한 부품의 변환이 다른 부품을 본다(길이 덮는 지형).
         * @return 루트를 짓지 못했거나 스폰한 부품 수가 노드 수와 다르면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool collectPrefabObjects( Scene& scene, const PrefabAsset& asset, vector<SceneCookObject>& outListObject );
        /** @brief 올라온 변환을 이름 순으로 @p listObject 에 겁니다. 곁 출력 id 는 쿠킹본 @p cookedPath 옆이다. 변환이 실패하면 false 입니다. 씬 · 프리팹 쿠킹이 같이 쓴다. */
        [[nodiscard]] static bool applyToObjects( const vector<SceneCookObject>& listObject, string_view cookedPath );
        /**
         * @brief 펼친 프리팹 @p inoutAsset(`PrefabCache::flattenNestedInstances` 뒤)을 `collectPrefabObjects` 로 지어 `applyToObjects` 를 걸고, 상태가 바뀐 부품만 다시 씁니다.
         * @details 변환이 고친 오브젝트가 그 변환을 받은 부품이 아닐 수 있어(길이 덮는 지형) 반환값이 아니라 고치기 전후 상태 글로 바뀐 부품을 가른다.
         */
        [[nodiscard]] static bool applyToPrefab( PrefabAsset& inoutAsset, string_view cookedPrefabPath );
        /** @brief 펼친 프리팹 @p asset 을 `collectPrefabObjects` 로 지어 이 변환의 곁 출력을 @p outputPath 에 씁니다. 대상 타입이 어느 부품에도 없으면 `Skipped` 다. */
        [[nodiscard]] CookOutputResult writePrefabOutput( const PrefabAsset& asset, const AbsolutePath& outputPath ) const;

        static constexpr const utf8* kEntryType = "Scene cook transform";

        const string& getEntryName() const { return _name; }
        /** @brief 꼬리 · 타입 이름 · 두 함수가 모두 찼는지입니다(이름은 `NamedEntryRegistry` 가 본다). */
        bool isEntryValid() const { return _outputSuffix.empty() == false && _componentTypeName.empty() == false && _pTransform != nullptr && _pWrite != nullptr; }
        /** @brief 등록 목록입니다(이름 순 — 쿠커가 도는 차례가 모듈 로드 순서에 달리지 않게). 목록은 항목의 주소를 쥔다. */
        static RegistrationList<const SceneCookProcessor>& getEntries();
        /** @brief 올라온 변환입니다(이름 순). */
        static const vector<const SceneCookProcessor*>& getTransforms() { return getEntries().getItems(); }
    };

    /** @brief 쿠킹 변환 표입니다(구독으로 올리기 · 이름 찾기). */
    using SceneCookProcessorRegistry = NamedEntryRegistry<SceneCookProcessor>;

    /**
     * @struct RenderFeatureSource
     * @brief 씬 · 프리팹 컴포넌트가 아닌 데이터 파일(카메라 프리셋 렌즈 …)이 실행 중에 켜는 렌더 기능을 쿠킹의 패스 대조에 알리는 출처 하나와 그 목록입니다.
     * @details 쿠커는 GameFramework 형식을 읽지 못해 그 파일을 아는 개발 모듈이 올린다(쿠킹 변환과 같은 까닭). 쿠커는 팩이 담는 파일만 대조한다(`ShippedRenderFeatureCheck`).
     */
    struct SW_DEV_ENGINE_API RenderFeatureSource
    {
        /** @brief 에셋 @p assetID 를 읽어 켜는 기능을 @p outList 에 한 번씩 더합니다. 읽지 못하면 이유를 남기고 false 입니다. */
        using CollectFunction = bool ( * )( string_view assetID, vector<RenderPipelineFeature>& outList );

        const utf8*     _pName{ nullptr }; ///< 출처 이름(로그 · 테스트)
        string_view     _extension{};      ///< 이 출처가 읽는 원본 확장자(`.cameras.xml`)
        CollectFunction _pCollect{ nullptr };

        static constexpr const utf8* kEntryType = "Render feature source";

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _extension.empty() == false && _pCollect != nullptr; }
        /** @brief 등록 목록입니다(이름 순 — 대조 차례가 모듈 로드 순서에 달리지 않게). */
        static RegistrationList<const RenderFeatureSource>& getEntries();
    };

    /** @brief `SW_STATIC_REGISTRATION` 이 두는 렌더 기능 출처의 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( RenderFeatureSourceAutoRegister, RenderFeatureSource );

    /** @class SceneCookProcessorAutoRegister @brief 변환 하나를 모듈이 로드된 동안 목록에 올리는 정적 등록자입니다(그 변환의 .cpp 에 하나). 항목을 제가 든다. */
    class SceneCookProcessorAutoRegister
    {
    public:
        SceneCookProcessorAutoRegister( CookerID cooker, const utf8* pOutputSuffix, const utf8* pComponentTypeName, SceneCookProcessor::TransformFunction pTransform,
                                        SceneCookProcessor::WriteFunction pWrite, source_location site = source_location::current() )
            : _transform{ cooker, string( CookCodeDigest::getName( cooker ) ), string( pOutputSuffix ), string( pComponentTypeName ), pTransform, pWrite }
            , _autoRegister{ &_transform, &SceneCookProcessorRegistry::subscribeEntry, site }
        {
        }

        SceneCookProcessorAutoRegister( const SceneCookProcessorAutoRegister& )            = delete;
        SceneCookProcessorAutoRegister& operator=( const SceneCookProcessorAutoRegister& ) = delete;

    private:
        SceneCookProcessor                            _transform;    ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticAutoRegister<const SceneCookProcessor*> _autoRegister; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
