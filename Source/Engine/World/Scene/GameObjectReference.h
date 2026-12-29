/**
 * @file GameObjectReference.h
 * @brief 씬 · 프리팹 파일을 넘는 오브젝트 참조(언리얼 `FSoftObjectPath` 의 "패키지 경로 + 하위 오브젝트 경로" 자리)입니다.
 * @details 파일 안의 참조는 씬 오브젝트의 파일 id 로 잇는다(`ObjectStateBatch`). 파일을 넘는 참조는 (씬의 에셋 GUID, 파일 id) 두 칸이다.
 *          오브젝트마다 영속 GUID 를 새로 싣지 않은 이유: 파일 id 가 이미 그 파일 안에서 영속 키다 — 한 번 준 id 는 오브젝트가 사라져도 다시 주지 않는다
 *          (`Scene::computeNextFileID`). 그래서 (파일, 파일 id) 가 오브젝트를 영원히 하나만 가리키고, 씬 파일 형식을 바꾸지 않아도 된다.
 *          씬은 경로가 아니라 GUID(`AssetRef`)로 적는다 — 씬 파일을 옮겨도 컴포넌트 칸 · 세이브의 참조가 이어진다(언리얼은 리다이렉터가 맡는 자리).
 *          오브젝트를 다른 파일로 옮기는 일(잘라 붙이기)은 새 오브젝트로 본다.
 *
 *          해석은 결과를 형식으로 가른다(`GameObjectResolveResult`). 대상 씬이 올라와 있지 않은 것과 씬 안의 그 씬 오브젝트가 내려가 있는 것(스트리밍 셀 · 데이터 레이어)은 정상 상태이고,
 *          씬은 있는데 파일 id 가 없는 것(지운 오브젝트)은 데이터 결함이다 — 부르는 쪽이 둘을 다르게 다룬다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class Scene;
    class SceneSubsystem;
    class TypeRegistry;

    /** @brief `GameObjectReference::resolve` 의 결과입니다. */
    ENUM()
    enum class GameObjectResolveResult : uint8
    {
        Resolved = 0,    ///< 살아 있는 오브젝트를 찾았다
        Unset,           ///< 비어 있는 참조다(씬 경로나 파일 id 가 없다)
        SceneNotLoaded,  ///< 대상 씬이 올라와 있지 않다(정상 — 하위 레벨 · 스트리밍 셀이 내려가 있다)
        ObjectMissing,   ///< 씬은 있는데 그 파일 id 의 씬 오브젝트가 없다(지운 오브젝트 — 데이터 결함)
        ObjectNotLoaded, ///< 씬은 있고 그 씬 오브젝트가 오브젝트 없이 들려 있다(정상 — 내려간 셀 · 꺼진 레이어 · 짓지 않은 하위 레벨, `Scene::isFileIDHeld`)
    };

    /**
     * @struct GameObjectReference
     * @brief (씬, 그 파일의 씬 오브젝트 파일 id) 입니다. 컴포넌트의 `PROPERTY` 로 둡니다.
     */
    REFLECT()
    struct SW_API GameObjectReference
    {
        REFLECT_BODY();

        /** @brief 대상 씬입니다. 저장 꼴은 GUID 참조입니다. */
        PROPERTY( SkipIfEmpty )
        AssetRef<SceneDocument> _targetScene;

        /** @brief 대상 씬 오브젝트의 파일 id(씬 파일 `<gameObjectNode id>`)입니다. 0 은 비어 있음입니다. */
        PROPERTY()
        uint64 _fileID{ 0 };

        bool operator==( const GameObjectReference& other ) const { return _fileID == other._fileID && _targetScene == other._targetScene; }

        /**
         * @brief @p scene 의 오브젝트 @p objectID 를 가리키는 참조를 만듭니다. 오브젝트에 파일 id 가 없으면 지금 줍니다(다음 저장이 그 id 를 씁니다).
         * @return 씬에 원본 경로가 없거나(저장한 적 없는 씬) 오브젝트가 없으면 false 이고 @p outReference 는 비웁니다.
         */
        [[nodiscard]] static bool tryMakeReference( Scene& scene, uint64 objectID, GameObjectReference& outReference );
        /**
         * @brief @p scene 의 파일 id @p fileID 를 가리키는 참조를 만듭니다. 그 씬 오브젝트가 내려가 있어도(스트리밍 셀 · 데이터 레이어) 됩니다 — 파일 id 는 오브젝트 없이도 정체다.
         * @return 씬에 원본 경로가 없거나 @p fileID 가 0 이면 없음입니다.
         */
        [[nodiscard]] static optional<GameObjectReference> makeFileReference( const Scene& scene, uint64 fileID );
        /**
         * @brief 올라와 있는 모든 씬(로드된 씬 + 미리보기 씬, `SceneSubsystem::collectAllScenes`)의 컴포넌트 중에 @p targetScene 의 오브젝트 @p objectID 를 가리키는 `GameObjectReference` 칸(`vector<GameObjectReference>` 같은 컨테이너 칸과 리플렉션 구조체 안의 칸 포함)이 있는지 봅니다. 있으면 첫 하나를 @p outHolder 에 적습니다("씬/오브젝트.컴포넌트.프로퍼티").
         * @details 오브젝트를 씬 파일 밖으로 옮기기(다시 스폰되는 쪽으로 넘기기) 전에 부른다 — 옮기면 그 파일 id 가 다음 로드에 사라져 참조가 끊긴다.
         *          @p typeRegistry 는 구조체 안의 칸을 보려고 필수로 받는다(없을 때 구조체 안을 건너뛰고 통과시키는 길을 두지 않는다).
         *          파일 id 를 준 적 없는 오브젝트는 참조가 있을 수 없어 false 이고, 이 함수는 파일 id 를 새로 주지 않는다.
         */
        [[nodiscard]] static bool tryGetReferenceTo( const SceneSubsystem& sceneManager, const TypeRegistry& typeRegistry, const Scene& targetScene, uint64 objectID, string& outHolder );
        /** @brief 리플렉션 타입 이름이 `GameObjectReference` 인지 봅니다(이 타입 이름 비교는 여기 한 곳이다). */
        [[nodiscard]] static bool isReferenceTypeName( const hashed_string& typeName );
        /** @brief 올라와 있는 씬들(`SceneSubsystem::getLoadedScenes`)에서 참조를 해석합니다. 찾으면 @p outObjectID 를 채웁니다. */
        [[nodiscard]] static GameObjectResolveResult resolve( const SceneSubsystem& sceneManager, const GameObjectReference& reference, uint64& outObjectID );
        /** @brief 씬 하나에서 해석합니다. 참조의 씬이 아니면 `SceneNotLoaded` 입니다. */
        [[nodiscard]] static GameObjectResolveResult resolveInScene( const Scene& scene, const GameObjectReference& reference, uint64& outObjectID );
        /** @brief @p scene 이 이 참조의 씬인지 봅니다 — GUID 로 견준다(열린 채 옮긴 씬도 같다). 정체성이 없는 씬 파일이면 경로다. 저장한 적 없는 씬이면 false 입니다. */
        [[nodiscard]] bool isTargetScene( const Scene& scene ) const;

    private:
        bool isSet() const { return _targetScene.empty() == false && _fileID != 0; }
    };
} // namespace sw
