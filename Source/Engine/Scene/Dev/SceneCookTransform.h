/**
 * @file SceneCookTransform.h
 * @brief 쿠킹이 산 오브젝트에 거는 변환과 그 곁 출력(쿠킹본마다 파일 하나)의 등록 목록, 그리고 씬 · 프리팹에서 변환 대상 오브젝트를 모으는 길입니다. 개발 전용 소스라 배포 구성은 짓지 않는다.
 * @details 쿠커(DevTools)는 GameFramework 를 볼 수 없고 GameFramework 의 개발 모듈(GameFrameworkDev)은 DevTools 를 볼 수 없다. 둘 다 보는 층이 엔진이라 표와 모으기를 여기 둔다.
 *          변환 하나는 두 함수다. 오브젝트 고치기(`_pTransform`)는 씬 쿠킹이 문서를 지은 뒤 · 엔티티 상태를 바이너리로 굽기 전에, 프리팹 쿠킹이 중첩 인스턴스를 펼친 뒤에 돈다.
 *          산 오브젝트를 보므로 프리팹 인스턴스 · 중첩 씬 멤버도 문서 글과 같은 길로 잡힌다. 곁 출력 쓰기(`_pWrite`)는 쿠킹본마다 따로 도는 작업 하나(쿠킹 기록은 작업 하나에 출력 하나)이고,
 *          같은 모으기로 같은 오브젝트를 받는다. 두 함수는 출력 id 와 오브젝트 키로만 만난다(HLOD 메시 쿠커와 같은 꼴). 언리얼 쿠커의 `PreSave` 에서 에디터 전용 액터를 런타임 형으로 바꾸는 자리다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Content/CookJob.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    class PrefabAsset;
    class Scene;

    struct SceneDocument;

    /** @brief 곁 출력 쓰기의 결과입니다. */
    enum class SceneCookOutputResult : uint8
    {
        Written, ///< 출력 파일을 썼다
        Skipped, ///< 이 쿠킹본에는 바꿀 것이 없다(출력이 없다)
        Failed,  ///< 쓰지 못했다(이유는 쓰는 쪽이 오류로 남긴다)
    };

    /** @brief 오브젝트 고치기의 결과입니다. */
    enum class SceneCookTransformResult : uint8
    {
        Unchanged, ///< 이 오브젝트에는 바꿀 것이 없다
        Changed,   ///< 바꿨다(프리팹 부품은 바뀐 것만 상태 글을 다시 쓴다)
        Failed,    ///< 바꾸지 못했다(이유는 변환이 오류로 남긴다). 쿠킹이 실패한다
    };

    /** @brief 쿠킹이 상태를 굽는 산 오브젝트 하나와 그 키입니다. 씬은 엔티티 파일 id, 프리팹은 부품 번호(루트 0, 펼친 노드 i 는 i + 1)다. */
    struct SceneCookObject
    {
        GameObject* _pObject{ nullptr };
        uint64      _key{ 0 };
    };

    /**
     * @brief 쿠킹 변환 하나와, 올라온 변환 목록(static)입니다. 항목은 올린 모듈이 소유합니다.
     * @details 목록은 쿠킹 스레드 · 모듈 로더에서 부른다. 쿠커는 올린 순서가 아니라 이름 순으로 돌린다(쿠킹 결과가 모듈 로드 순서에 달리지 않게).
     */
    struct SW_API SceneCookTransform
    {
        /** @brief 오브젝트 @p object(키 @p key)를 고칩니다. 곁 출력을 가리킬 때는 @p outputID(쿠킹 폴더 기준)를 적는다. */
        using TransformFunction = SceneCookTransformResult ( * )( GameObject& object, uint64 key, string_view outputID );
        /** @brief 쿠킹본 하나의 대상 오브젝트 @p listObject 로 곁 출력을 @p outputPath 에 씁니다. 바꿀 것이 없으면 `Skipped` 다. */
        using WriteFunction = SceneCookOutputResult ( * )( const vector<SceneCookObject>& listObject, const AbsolutePath& outputPath );

        string            _name;              ///< 쿠킹 작업 이름이자 코드 지문 입력 목록(`Config/Dev/CookCodeInputs.json`)의 키
        string            _outputSuffix;      ///< 쿠킹본(`<x>.scene.bin` · `<x>.prefab.bin`) 옆 곁 출력의 꼬리. `.bin` 을 이것으로 바꾼다(예: `.road.mesh`)
        string            _componentTypeName; ///< 변환이 보는 컴포넌트 타입 이름. 펼친 프리팹의 어느 부품 상태 글에도 이 이름이 없으면 그 프리팹을 짓지 않는다
        TransformFunction _pTransform{ nullptr };
        WriteFunction     _pWrite{ nullptr };

        /** @brief 쿠킹본 경로 @p cookedPath(`*.bin`) 옆 이 변환의 곁 출력 id 입니다. 씬과 프리팹이 같은 이름이어도 겹치지 않게 `.scene` · `.prefab` 은 남긴다. 쿠킹본 경로가 아니면 빈 글입니다. */
        string makeOutputID( string_view cookedPath ) const;
        /** @brief 곁 출력 작업의 키 값입니다. 쿠커 이름과 코드 지문은 변환 이름이고, 설정 해시는 리플렉션 지문이다(씬 · 프리팹 쿠킹과 같다 — 고칠 칸의 배치가 타입 표에서 온다). */
        CookJobDesc makeCookJobDesc( uint64 reflectionDigest ) const;

        /** @brief 문서 @p doc 를 지은 씬 @p scene 에서 쿠킹이 상태를 굽는 엔티티(상태 글이 있는 엔티티)의 오브젝트를 파일 id 키로 모읍니다. */
        static void collectSceneObjects( const Scene& scene, const SceneDocument& doc, vector<SceneCookObject>& outListObject );
        /**
         * @brief 펼친 프리팹 @p asset 을 실행 때 스폰과 같은 길로 @p scene 에 통째로 짓고(루트 상태, 중첩 노드는 부모 부품의 붙는 자리에 스폰) 부품을 부품 번호 키로 모읍니다.
         * @details `collectSceneObjects` 의 짝이다. 변환(`applyToObjects`)과 곁 출력(`_pWrite`)은 씬과 프리팹이 같은 함수를 쓰고 모으기만 다르다.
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
        [[nodiscard]] SceneCookOutputResult writePrefabOutput( const PrefabAsset& asset, const AbsolutePath& outputPath ) const;

        /** @brief 변환을 올립니다. 이름 · 꼬리 · 타입 이름 · 함수가 비었거나 같은 이름의 다른 항목이 있으면 오류를 남기고 false 입니다. 목록은 @p transform 의 주소를 쥔다. */
        [[nodiscard]] static bool registerTransform( const SceneCookTransform& transform );
        /** @brief 올린 그 항목을 뺍니다. 없으면 false 입니다. */
        static bool unregisterTransform( const SceneCookTransform& transform );
        /** @brief 올라온 변환입니다(이름 순). */
        static const vector<const SceneCookTransform*>& getTransforms();
        /** @brief 이름으로 찾습니다. 없으면 nullptr 입니다. */
        static const SceneCookTransform* findTransform( string_view name );
    };
} // namespace sw

namespace sw
{
    /** @class SceneCookTransformRegistrar @brief 변환 하나를 모듈이 로드된 동안 목록에 올리는 정적 등록자입니다(그 변환의 .cpp 에 하나). 항목을 제가 든다. */
    class SceneCookTransformRegistrar
    {
    public:
        SceneCookTransformRegistrar( const utf8* pName, const utf8* pOutputSuffix, const utf8* pComponentTypeName, SceneCookTransform::TransformFunction pTransform,
                                     SceneCookTransform::WriteFunction pWrite, SourceLocation site = SourceLocation::current() )
            : _transform{ string( pName ), string( pOutputSuffix ), string( pComponentTypeName ), pTransform, pWrite }
            , _registrar{ &_transform, &SceneCookTransformRegistrar::add, &SceneCookTransformRegistrar::remove, site }
        {
        }

        SceneCookTransformRegistrar( const SceneCookTransformRegistrar& )            = delete;
        SceneCookTransformRegistrar& operator=( const SceneCookTransformRegistrar& ) = delete;

    private:
        [[nodiscard]] static bool add( const SceneCookTransform* pTransform ) { return SceneCookTransform::registerTransform( *pTransform ); }
        static void               remove( const SceneCookTransform* pTransform ) { (void)SceneCookTransform::unregisterTransform( *pTransform ); }

        SceneCookTransform                         _transform; ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticRegistrar<const SceneCookTransform*> _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
