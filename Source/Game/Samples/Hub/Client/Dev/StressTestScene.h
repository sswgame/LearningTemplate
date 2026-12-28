/**
 * @file StressTestScene.h
 * @brief 메시 벤치 하네스입니다. `-gv_stressTestMeshes=N` 으로 켜지는 측정용 씬입니다.
 * @details 허브가 벤치를 가지고 있는 이유는 하나다. 렌더 경로를 측정하려면 그릴 오브젝트를 씬에 올려야 하고, 씬을 만드는 일은 엔진이 아니라 게임의
 *          일이다. 부하 시나리오(`Content/game/hub/dev/automation/testbed/load/` 의 `.scenario.xml`)가
 *          이 플래그에 기대고 있으므로 타깃과 플래그 이름은 바꾸지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneTransformHierarchy.h"

#include "Game/Samples/Hub/Client/Dev/StressTestPrefabField.h"
#include "Game/Samples/Hub/Client/Dev/StressTestSceneSettings.h"

#include "Foundation/Base/ComponentHandle.h"

#include <type_traits>

namespace sw
{
    /** @brief 벤치가 카메라를 맞추는 보기 모드입니다. 여러 벤치를 함께 켜면 열거 순서가 높은 모드가 정합니다. `despawn` 이 격자로 되돌립니다. */
    enum class FramingMode : uint32
    {
        Grid,      ///< 큐브 격자(기본).
        Prefab,    ///< `-gv_stressTestPrefab` 프리팹 격자.
        Character, ///< `-gv_stressTestCharacters` 캐릭터 줄(또는 격자).
        Combat,    ///< `-gv_stressTestCombat` 전투 연출.
        Ragdoll,   ///< `-gv_stressTestRagdolls` 래그돌 군중.
        Rig,       ///< `-gv_stressTestRig` 후처리 리그 기사.
        Face,      ///< `-gv_stressTestFaces` 테스트 머리 줄.
        Count,
    };

    /**
     * @struct FramingInput
     * @brief 카메라 맞춤이 읽는 입력 값을 모은 구조입니다. 마지막으로 맞춘 값과 달라지면 다시 맞춥니다.
     * @details 맞춤이 새 입력(`-gv_stressTest…`)을 읽게 되면 여기에 필드를 더하고 `captureFramingInput` 이 채웁니다. 비교는 바이트 단위라
     *          필드를 더해도 비교에서 빠지지 않습니다. 모든 필드가 정수라 빈틈 · 부동소수점이 없음을 아래 `static_assert` 가 지킵니다
     *          (부동소수점을 더하면 컴파일이 멈춥니다. 정수로 바꾸어 담습니다). 읽지 않는 필드는 0 으로 두어 상관없는 값이 맞춤을 부르지 않게 합니다.
     */
    struct FramingInput
    {
        FramingMode mode{ FramingMode::Grid };
        uint32      cameraSerial{ 0 }; ///< 씬 카메라 레지스트리의 변경 일련번호. 맞춘 뒤에 생기거나 교체된 카메라(늦게 만들어지는 에디터 씬 뷰 카메라)도 맞추게 합니다.
        uint32      gridSide{ 0 };     ///< 격자 한 변의 큐브 수(Grid).
        int32       characters{ 0 };   ///< `-gv_stressTestCharacters`(Character · Combat · Ragdoll 의 깊이 계산이 읽습니다).
        int32       columns{ 0 };      ///< `-gv_stressTestCharacterColumns`(위와 같음).
        int32       faces{ 0 };        ///< `-gv_stressTestFaces`(Face).
        uint32      rigCount{ 0 };     ///< 리그 기사 수(Rig).
        int32       rigView{ 0 };      ///< `-gv_stressTestRigView`(Rig).

        bool operator==( const FramingInput& other ) const { return Memory::compare( this, &other, sizeof( FramingInput ) ) == 0; }
        bool operator!=( const FramingInput& other ) const { return operator==( other ) == false; }
    };
    static_assert( std::has_unique_object_representations_v<FramingInput>, "FramingInput 은 빈틈 · 부동소수점 없이 정수 필드만 가져야 바이트 비교가 맞다." );

    /** @brief 지금 모드 @p current 와 새 스폰이 요청한 @p requested 중 카메라를 정할 모드를 고릅니다(열거 순서가 높은 쪽). */
    inline FramingMode selectFramingMode( FramingMode current, FramingMode requested )
    {
        return static_cast<uint32>( requested ) > static_cast<uint32>( current ) ? requested : current;
    }

    class CameraComponent;
    class DirectionalLightComponent;
    class FacialAnimationComponent;
    class GameObject;
    class GameObjectManager;
    class Material;
    class MaterialInstance;
    class Mesh;
    class MeshComponent;
    class MeshInstanceBatch;
    class RagdollComponent;
    class Scene;
    class SkeletalMeshComponent;
    class Skeleton;
    class SocketSet;

    /**
     * @class StressTestScene
     * @brief 큐브 격자를 만들고 매 프레임 흔들어 렌더 경로를 실제로 실행합니다.
     */
    class StressTestScene
    {
    public:
        StressTestScene();
        ~StressTestScene();

        StressTestScene( const StressTestScene& )            = delete;
        StressTestScene& operator=( const StressTestScene& ) = delete;

        /**
         * @brief `-gv_stressTestMeshes=N` 이 주어졌으면 벤치 씬을 만듭니다.
         * @details 배치 값과 튜닝 값은 `bench_scene.xml`(`StressTestSceneSettings`)에서 읽습니다. 읽지 못하면 오류를 남기고 아무것도 만들지 않습니다.
         *          여러 번 불러도 됩니다. 상태 복원(모듈 리로드, RHI 교체)이 씬을 교체한 뒤 HubGame 이
         *          다시 부릅니다. 벤치 오브젝트는 스냅샷을 만들기 직전에 despawn 으로 정리하므로, 복원한 뒤에는 씬에 없습니다.
         * @return 실제로 만들었으면 true 를 반환합니다. 플래그가 없거나 0 이면 false 입니다.
         */
        [[nodiscard]] bool spawnFromGlobals();

        /**
         * @brief 벤치가 만든 오브젝트(큐브, 주 광원)를 씬에서 정리합니다. 멱등입니다.
         * @details 상태 스냅샷 직전에 부른다. 절차 생성물은 스냅샷에 실을 이유가 없고, 실리면 복원된 것은
         *          핸들과 다른 오브젝트인 데다 메시가 없는 유령이다. 스냅샷 규칙은 게임의 것이라
         *          (GameInstance 훅) 엔진 API 를 건드리지 않는다.
         */
        void despawn();

        /** @brief 벤치 큐브를 움직입니다. 비어 있으면 아무것도 하지 않습니다. */
        void update( GameSeconds deltaTime );

        /** @brief 벤치가 씬을 만들어 두었으면 true 를 반환합니다. */
        bool isActive() const { return _benchMeshes.empty() == false || _instanceBatches.empty() == false || _framingMode != FramingMode::Grid; }

    private:
        /** @brief 씬을 확보하고 큐브 meshCount 개를 격자로 채웁니다. */
        void spawn( uint32 meshCount );
        /** @brief 활성 씬을 반환합니다. 없으면 빈 씬을 만들고 기본 카메라를 보장합니다. 만들지 못하면 오류를 남기고 nullptr 입니다. */
        static Scene* ensureBenchScene();
        /** @brief 메시 종류(도형을 섞은 같은 기하의 사본) @p variantCount 개를 `_meshVariants` 에 만듭니다. 도형을 만들지 못하면 false 입니다. */
        [[nodiscard]] bool createMeshVariants( uint32 variantCount, uint32 shapeCount );
        /** @brief 설정의 스캔 소품을 메시 종류로 둡니다(종류마다 자기 PBR 머티리얼). 하나라도 읽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool createScanPropVariants();
        /** @brief 투명 큐브가 돌려 쓸 머티리얼 인스턴스 3 개를 만듭니다(유리 머티리얼을 읽지 못하면 비어 있는 채로 둡니다). */
        void createTransparentMaterials( vector<shared_ptr<MaterialInstance>>& outList );
        /** @brief `-gv_stressTestInstanced=1`: 씬 컴포넌트 없이 메시 종류마다 인스턴스 배치 하나로 큐브 격자를 채웁니다. */
        void spawnInstancedGrid( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 meshCount, uint32 meshVariantCount, uint32 side, float32 origin );
        /** @brief 큐브마다 오브젝트를 만들어 격자를 채웁니다. 큐브별 머티리얼과 투명 비율은 이 경로에만 있습니다. */
        void spawnCubeGrid( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 meshCount, uint32 side, float32 origin, uint32 transparentPercent,
                            const vector<shared_ptr<MaterialInstance>>& transparentMaterials );
        /** @brief 지금 만든 벤치(얼굴, 리그, 래그돌, 캐릭터, 격자)에 맞춰 활성 씬의 카메라를 다시 맞춥니다. */
        void refreshFraming();
        /**
         * @brief @p requested 가 지금 모드보다 높으면 모드를 올리고, 모드에 맞는 맞춤 함수를 불러 @p pScene 의 카메라를 맞추고 그때의 입력을 `_framedInput` 에 적습니다.
         * @details 모든 모드의 맞춤은 이 한 곳을 지납니다. 스폰은 자기 모드를 @p requested 로 넘깁니다.
         */
        void applyFraming( Scene* pScene, FramingMode requested );
        /** @brief 지금의 보기 모드, 그 모드의 맞춤이 읽는 입력 값(`-gv_stressTest…`), @p pScene 의 카메라 일련번호를 모읍니다. 일련번호를 담아 맞춘 뒤에 생긴 카메라를 놓치지 않습니다. */
        FramingInput captureFramingInput( const Scene* pScene ) const;
        /** @brief @p pScene 의 카메라 레지스트리 변경 일련번호입니다(없으면 0). 수가 아니라 번호라 한 프레임의 교체도 잡습니다. */
        static uint32 getCameraSerial( const Scene* pScene );
        /** @brief 격자 둘레의 광원, 바닥, 카메라, 뷰를 만듭니다. 두 격자 경로가 함께 씁니다. */
        void finishGrid( Scene* pScene, uint32 side );
        /** @brief 리그 데모의 기울어진 바닥을 만듭니다. 물리용 상자와, 같은 위치와 크기의 큐브로 이루어집니다. */
        void spawnRigSlope( Scene* pScene, GameObjectManager& objects, float32 halfWidth );
        /** @brief 리그 데모의 시선 목표(작은 구)를 만듭니다. */
        void spawnRigLookTarget( Scene* pScene, GameObjectManager& objects );
        /** @brief 리그 데모의 기사 한 명을 스폰합니다. 몸, 무기, 망토 유닛과 리그를 붙입니다. */
        void spawnRigKnight( GameObjectManager& objects, uint32 index, float32 origin, bool bRig, const shared_ptr<SocketSet>& weaponSockets );
        /**
         * @brief 본 하나("root")짜리 데이터 스켈레톤을 만듭니다. 리그(`PoseModifierComponent`)는 암묵 스켈레톤을 받은 유닛에 묶이지 않으므로(`SkeletalMeshComponent::hasDataSkeleton`),
         *        스킨 없는 무기 유닛은 이것을 `setSkeleton` 으로 받아야 리그가 루트 본을 움직인다.
         */
        static shared_ptr<const Skeleton> createSingleBoneSkeleton();
        /** @brief 기사에게 붙는 무기 유닛을 만들고 그 유닛 컴포넌트를 반환합니다(만들지 못하면 nullptr). 리그가 오른손 소켓 위치를 따라갑니다. */
        SkeletalMeshComponent* spawnRigWeapon( GameObjectManager& objects, GameObject* pKnight, SkeletalMeshComponent* pBody, bool bRig );
        /** @brief 기사에게 붙는 망토 유닛을 만듭니다. 루트 뼈는 가슴 위치를 따라가고, 나머지 사슬 뼈는 스프링으로 움직입니다. */
        void spawnRigCape( GameObjectManager& objects, GameObject* pKnight, SkeletalMeshComponent* pBody, bool bRig );
        struct BenchCharacter;
        struct FramingOps; ///< 화면 맞춤 방식 하나의 입력 채우기와 맞추기(cpp 의 줄 표)
        /** @brief `-gv_stressTestCharacters=N`: 스킨드 캐릭터 N 명을 한 줄로 스폰하고 Idle 과 Walking_A 를 번갈아 재생합니다. */
        void spawnCharacters( uint32 characterCount );
        /**
         * @brief 캐릭터 하나(기사 또는 `-gv_stressTestCharacterPrefab`)를 @p index 번째 자리에 만들어 @p outCharacter 에 적습니다. 첫 스폰과 갈아 끼우기가 함께 씁니다.
         * @return 만들지 못하면 오류를 남기고 false 입니다. 그때까지 만든 것은 @p outCharacter 에 남아 `despawn` 이 치웁니다.
         */
        [[nodiscard]] bool spawnCharacter( GameObjectManager& objects, uint32 index, BenchCharacter& outCharacter ) const;
        /** @brief 캐릭터와 그 부품 유닛을 지우고 지운 오브젝트 수를 반환합니다. */
        static uint32 destroyCharacter( GameObjectManager& objects, BenchCharacter& inoutCharacter );
        /** @brief `-gv_stressTestPrefab` 프리팹 격자를 세웁니다. */
        void spawnPrefabs();
        /**
         * @brief `-gv_stressTestCharacterFollowers` · `-gv_stressTestCharacterWeapon`: 캐릭터 @p pBody 에 리더 포즈로 따르는 부품 유닛과 리그가 붙은 무기 유닛을 만듭니다(애니메이션 의존 레벨 · 성분 측정).
         * @details 부품은 메시 없이 몸과 같은 스켈레톤만 가져 의존 순서의 비용만 잰다. 무기는 가장 깊은 부품(없으면 몸)을 리그 대상으로 삼아 한 레벨 더 깊다.
         */
        void spawnCharacterParts( GameObjectManager& objects, uint32 characterIndex, SkeletalMeshComponent* pBody, vector<ComponentHandle>& outParts ) const;
        /** @brief `-gv_stressTestCharacterBlend=1`: 프리팹 캐릭터 @p character 의 2D 블렌드 파라미터 둘을 인덱스 해시로 벤치 데이터 범위 안에 정합니다. 애니메이터나 이름이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool randomizeBlendParameters( GameObject& character, uint32 characterIndex ) const;
        /** @brief `-gv_stressTestCombat=1`: 전투 연출(KayKit 스켈레톤 적, 칼, 강체 바닥, 연출 컴포넌트)을 스폰합니다. */
        void spawnCombat();
        /** @brief `-gv_stressTestRagdolls=N`: 래그돌을 가진 스켈레톤 N 명을 격자로 세웁니다. */
        void spawnRagdolls( uint32 ragdollCount );
        /** @brief 군중의 일부를 프레임마다 래그돌 ↔ 기상으로 바꿉니다(`-gv_stressTestRagdollPeriod`). */
        void updateRagdollChurn( GameObjectManager* pObjects );
        /** @brief 반폭 @p halfExtent 의 줄이 화면에 가득 차도록 씬의 카메라를 맞춥니다. 허리 높이를 바라봅니다. 뒤로 @p depth 만큼 행이 있으면 앞 위쪽에서 내려다봅니다. */
        void frameCharacterCameras( Scene* pScene, float32 halfExtent, float32 depth ) const;
        /** @brief `-gv_stressTestCharacters` · `-gv_stressTestCharacterColumns` 의 배치입니다. */
        StressTestGridLayout makeCharacterLayout() const;
        /** @brief `-gv_stressTestFaces=N`: 테스트 머리 N 개를 한 줄로 스폰합니다(표정, 립싱크, 깜빡임, 시선). */
        void spawnFaces( uint32 faceCount );
        /** @brief 음성이 끝난 얼굴이 다시 말하게 합니다. 음성이 측정 창보다 짧아 한 번만 말하면 창 대부분에서 립싱크가 돌지 않습니다. */
        void updateFaces( GameObjectManager* pObjects );
        /** @brief 머리 줄을 정면에서 보도록 카메라를 맞춥니다. */
        void frameFaceCameras( Scene* pScene );
        /** @brief 머리 줄이 화면 폭에 차는 카메라 거리(m)입니다. */
        float32 computeFaceCameraDistance( uint32 faceCount ) const;
        /**
         * @brief `-gv_stressTestRig=N`: 후처리 리그를 적용한 KayKit 기사 N 명을 경사면 위에 스폰합니다(StressTestScene.cpp). 발 디딤, 머리 시선,
         *        무기 손잡이 왼손 IK, 망토 스프링 본을 확인합니다. 무기와 망토는 각자 유닛(자식 오브젝트)이고 리그가 몸의 본을 따릅니다.
         */
        void spawnRigCharacters( uint32 characterCount );
        /** @brief 리그 데모의 프레임 갱신입니다. 시선 목표를 돌리고, 몸을 좌우로 돌려 망토가 흔들리게 하며, 거리 LOD 기준점(카메라)을 넘깁니다. */
        void updateRigCharacters( GameObjectManager* pObjects );
        /** @brief 리그 데모 카메라를 맞춥니다. 기사 한 명이면 상반신 가까이, 여럿이면 줄 전체를 봅니다. */
        void frameRigCameras( Scene* pScene );
        /** @brief 인덱스로부터 결정적인 밝은 색(적은 sRGB)을 만듭니다. */
        static SRGBColor makeBenchColor( uint32 index );
        /** @brief 인덱스가 투명 큐브인지 반환합니다(결정적 해시이므로 실행마다 같은 이미지가 나와 비교할 수 있습니다). */
        static bool isBenchTransparent( uint32 index, uint32 percent );
        /** @brief 격자 한 변의 절반 크기입니다. */
        static float32 computeHalfExtentOf( uint32 side, float32 spacing );

        /** @brief 씬에 주 광원을 만들고 그림자 볼륨을 격자 크기에 맞춥니다. */
        void spawnLight( Scene* pScene, float32 halfExtent );
        /**
         * @brief 큐브 하나를 격자 위치 index 에 만듭니다. 메시 종류, 위치, 시드, 무버까지 설정하며, 만든 메시 컴포넌트를 반환합니다.
         * @details 첫 스폰과 `-gv_stressTestSpawnChurn` 의 재스폰이 같은 함수를 쓴다. 투명 큐브와 큐브별 머티리얼은 첫 스폰에서만 적용한다.
         */
        MeshComponent* spawnCube( GameObjectManager* pObjects, Material* pSceneMaterial, uint32 index, uint32 side, float32 origin );
        /** @brief `-gv_stressTestSpawnChurn=N`: 프레임마다 큐브 · 캐릭터 · 프리팹 목록에서 저마다 가장 오래된 N 개를 지우고 같은 위치에 새로 만듭니다. */
        void updateSpawnChurn( GameObjectManager* pObjects, Scene* pScene );
        /**
         * @brief `-gv_stressTestUiNameplates=K`: 큐브 @p index 가 앞쪽 K 개 안에 들면 RTS 이름(이름 한 줄과 HP 막대)를 붙이고 true 를 반환합니다(StressTestScene.cpp).
         */
        [[nodiscard]] bool attachNameplate( GameObject& object, uint32 index ) const;
        /**
         * @brief 벤치 프레임을 세고, `-gv_stressTestWatchFrame` 프레임에 한 번 일어나는 감시 값을 시작합니다. 감시 값은 `-gv_stressTestUiHangulGlyphs` 의 새 한글 글리프와 `-gv_stressTestSceneLoadPath` 의 비동기 씬 로드입니다.
         */
        void updateProbes( GameObjectManager* pObjects );
        /**
         * @brief `-gv_stressTestLights=N` 개의 점광과 스포트라이트를 격자 위에 흩뿌립니다.
         * @details 위치는 결정적 해시로 정합니다. 실행마다 같은 이미지가 나와야 스크린샷을 비교할 수 있기 때문입니다.
         *          홀수 번째 광원은 스포트라이트입니다. 점광만 두면 원뿔 감쇠 경로가 한 번도 실행되지 않습니다.
         */
        void spawnBenchLights( Scene* pScene, float32 halfExtent );
        /**
         * @brief `-gv_stressTestGround=1` 이면 격자 아래에 바닥 평면을 깝니다.
         * @details 그림자를 받는 면입니다. 큐브만 떠 있으면 그림자가 어디에 생기는지 이미지로 확인할 수 없습니다.
         */
        void spawnGround( Scene* pScene, float32 halfExtent );
        /** @brief `-gv_stressTestViews=N` 이면 격자 둘레에 캡처 카메라(렌더 텍스처) N 개를 둡니다. */
        void spawnBenchViews( Scene* pScene, float32 halfExtent );
        /** @brief 씬의 모든 카메라를 격자에 맞춥니다(에디터 뷰포트 카메라 포함). */
        void frameCameras( Scene* pScene, uint32 side, float32 spacing );
        /** @brief 카메라 하나를 격자 전체가 들어오도록 뒤로 뺍니다. */
        void frameOneCamera( CameraComponent* pCamera, uint32 side, float32 spacing ) const;

        /**
         * @brief 머티리얼 스트레스입니다. 값, 집합, 퍼뮤테이션을 무작위로 바꿉니다.
         * @details `-gv_stressTestMaterialChurn*` 스위치 네 개가 모두 꺼져 있으면 바로 반환합니다. 자세한 이유는 그 스위치들의 주석에 있습니다.
         */
        void updateMaterialChurn( GameObjectManager* pObjects );
        /** @brief 외형 교체 스트레스(`-gv_stressTestAppearanceChurn=N`)입니다. N 프레임마다 프리팹 캐릭터의 외형 씨앗을 돌려 차림을 바꿉니다. */
        void updateAppearanceChurn( GameObjectManager* pObjects );
        /** @brief 인스턴스 하나의 값(색, 러프니스)을 무작위로 바꿉니다. */
        void churnInstanceValue( MaterialInstance* pInstance );
        /** @brief 목록에서 인스턴스를 해제합니다(마지막 참조면 여기서 파괴됩니다). 없으면 아무것도 하지 않습니다. */
        void releaseChurnInstance( const MaterialInstance* pInstance );

    private:
        /** @brief `bench_scene.xml` 에서 읽은 배치 값과 튜닝 값입니다. `spawnFromGlobals` 가 채웁니다. */
        StressTestSceneSettings _settings;
        /**
         * @brief 벤치 큐브의 핸들입니다. 씬이 큐브를 소유하므로 여기에는 주소가 없습니다.
         * @details 주의: 생 포인터를 보관하면 RHI 를 교체할 때 크래시가 납니다. 새 게임 인스턴스가 onInitialize 에서 큐브를
         *          만든 직후에 상태 복원이 씬을 통째로 지우고, 다음 update 가 해제된 주소에 setLocalPosition 을 호출하기 때문입니다.
         *          핸들은 조회 결과가 nullptr 이 될 뿐, 해제된 주소를 가리킬 수 없습니다.
         */
        vector<TComponentHandle<MeshComponent>> _benchMeshes;
        /**
         * @brief `-gv_stressTestInstanced=1` 의 큐브입니다. 메시 종류마다 배치 하나이며, 큐브 i 는 배치 i % 종류 수의 항목 i / 종류 수입니다.
         * @details 씬 컴포넌트가 없으므로 `_benchMeshes` 는 비어 있고, update 가 월드 행렬을 항목에 바로 쓴다.
         */
        vector<shared_ptr<MeshInstanceBatch>> _instanceBatches;
        uint32                                _instanceCubeCount;
        /**
         * @struct MeshVariant
         * @brief 메시 종류 하나입니다. 머티리얼 경로가 비면 씬 기본 머티리얼(원시 도형), 있으면 그 머티리얼(스캔 소품 — 컴포넌트가 머티리얼 캐시로 확보)로 그린다.
         */
        struct MeshVariant
        {
            shared_ptr<Mesh> _mesh;
            string           _materialPath;
        };
        /** @brief 벤치가 섞어 쓰는 메시 종류입니다. 큐브 i 는 i % 종류 수를 쓰며, 재스폰이 같은 종류를 다시 씁니다. */
        vector<MeshVariant> _meshVariants;
        /** @brief 재스폰이 다음에 교체할 큐브 위치입니다(라운드 로빈). */
        uint32 _churnCursor;
        /// @brief 프레임마다 다시 채우는 배치 쓰기 목록입니다. 큐브마다 세터를 부르지 않습니다(update 주석 참고).
        vector<SceneTransformWrite> _transformWrites;
        /** @brief 벤치가 만든 주 광원의 핸들입니다. despawn 이 정리할 때 씁니다. */
        TComponentHandle<DirectionalLightComponent> _keyLight;
        /**
         * @brief 벤치가 만든 큐브가 아닌 것들의 핸들입니다. 흩뿌린 라이트와 바닥 평면입니다.
         * @details 모듈 리로드와 RHI 교체는 `despawn()` 과 `spawnFromGlobals()` 를 한 쌍으로
         *          돈다. 주의: 벤치가 만든 것을 여기 적지 않으면 `despawn()` 이 정리하지 못해 그때마다
         *          한 벌씩 더 쌓이고, 측정하려는 경로가 측정을 망가뜨린다.
         */
        vector<ComponentHandle> _benchExtraList;
        /**
         * @struct BenchCharacter
         * @brief 벤치 캐릭터 하나입니다. 부품 · 무기 유닛은 몸의 자식이 아니라 따로 선 오브젝트라 몸과 함께 지우려면 여기 적어 둔다.
         */
        struct BenchCharacter
        {
            ComponentHandle         _body;
            vector<ComponentHandle> _parts;
        };
        /** @brief 자리 번호마다 지금 서 있는 캐릭터입니다. */
        vector<BenchCharacter> _characterList;
        /** @brief 다음에 갈아 끼울 캐릭터 자리입니다(라운드 로빈). */
        uint32 _characterChurnCursor;
        /** @brief `-gv_stressTestPrefab` 의 프리팹 격자입니다. */
        StressTestPrefabField _prefabField;
        /** @brief 반투명 큐브가 쓰는 머티리얼 에셋입니다(블렌드 모드와 퍼뮤테이션이 불투명과 다릅니다). */
        shared_ptr<Material> _glassMaterial;
        /**
         * @brief 벤치가 만든 머티리얼 인스턴스 전부입니다. 스트레스가 흔들 대상입니다.
         * @details 소유를 여기서도 가진다. 제거한 인스턴스를 이 목록에서도 해제해야 참조가 실제로
         *          사라지고, 그래야 요소 회수와 상수 버퍼 해제 경로가 돈다.
         */
        vector<shared_ptr<MaterialInstance>> _churnInstances;
        /** @brief 스트레스용 결정적 난수입니다(고정 시드) — 같은 프레임 수만큼 실행하면 같은 순서라 스크린샷 · 로그를 실행 사이에 비교한다. */
        DeterministicRandom32 _churnRandom;
        /** @brief 스트레스가 돈 프레임 수입니다. 키워드를 바꾸는 주기에 씁니다. */
        uint64 _churnFrame;
        /** @brief 외형 교체 스트레스가 돈 프레임 수입니다(`updateAppearanceChurn`). */
        uint64 _appearanceChurnFrame;
        /** @brief 애니메이션 누적 시간입니다. */
        float32 _benchElapsed;
        /** @brief 격자 한 변의 큐브 수. 카메라를 다시 맞출 때 씁니다. */
        uint32 _benchGridSide;
        /** @brief `updateProbes` 가 센 벤치 프레임 수입니다(감시 값을 거는 프레임을 고릅니다). */
        uint32 _probeFrame;
        /** @brief 늦게 생기는 에디터 카메라까지 한 번 더 맞췄으면 1. */
        uint8                  _bRefreshedCameras : 1;
        [[maybe_unused]] uint8 _reserved          : 7;
        /** @brief 리그 데모의 기사 몸 유닛 핸들입니다. 몸 돌리기와 걷기에 씁니다. */
        vector<TComponentHandle<SkeletalMeshComponent>> _rigBodies;
        /** @brief 래그돌 군중의 래그돌 컴포넌트 핸들입니다. */
        vector<TComponentHandle<RagdollComponent>> _ragdolls;
        /** @brief 음성을 되풀이하는 얼굴의 핸들입니다(`updateFaces`). */
        vector<TComponentHandle<FacialAnimationComponent>> _speakingFaces;
        /** @brief 래그돌 군중 격자의 반폭입니다(카메라를 다시 맞출 때 씁니다). */
        float32 _ragdollHalfExtent;
        /** @brief 래그돌 군중이 센 프레임 수입니다. */
        uint32 _ragdollFrame;
        /** @brief 리그 데모의 시선 목표(작은 구). */
        TComponentHandle<MeshComponent> _rigLookTarget;
        /** @brief 마지막으로 카메라를 맞출 때의 입력입니다. `captureFramingInput()` 이 이와 달라지면(시나리오가 `-gv_stressTest…` 를 도중에 바꾼 경우) `update` 가 다시 맞춥니다. */
        FramingInput _framedInput;
        /** @brief 지금의 보기 모드입니다. 스폰이 정하고 `despawn` 이 격자로 되돌립니다. */
        FramingMode _framingMode;
    };
} // namespace sw
