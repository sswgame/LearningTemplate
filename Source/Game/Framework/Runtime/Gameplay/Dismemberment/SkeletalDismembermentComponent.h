/**
 * @file SkeletalDismembermentComponent.h
 * @brief 절단 런타임입니다. 치명적 맞음이 잘라 낼 수 있는 몸 영역에 들면 그 영역을 몸 메시에서 빼고(자른 단면에는 캡을 붙입니다), 떨어진 조각을 자기 강체(볼록 껍질)를 가진
 *        오브젝트로 띄우고, 그 영역의 표면 상태에 피를 올립니다.
 * @details 형상 계산은 `DismemberResult::severRegions`(영역에서 잘린 삼각형 마스크와 캡 둘로)가 하고, 이 컴포넌트는 메시, 포즈, 물리를 연결한다.
 *          1. 유닛의 현재 스킨드 메시(인덱스 없는 삼각형 목록)를 위치로 이어(용접) 위상을 얻고, 몸 영역 테이블(`*.fit.xml` 의 `<Region>`, 본 가중치)로 정점마다 영역을 매긴다.
 *          2. 잘린 삼각형은 유닛 메시에서 빼고(남은 삼각형은 원래 정점 그대로이므로 UV 이음매가 유지된다) 남은 몸 캡을 스킨 정점으로 붙인다(보임 마스크 경로).
 *          3. 떨어진 조각(삼각형과 조각 캡)은 현재 포즈로 CPU 스키닝해 정적 메시로 만들고, 그 정점의 볼록 껍질을 셰이프로 한 동적 강체 오브젝트로 띄운다
 *             (같은 머티리얼, 레이어 `_pieceLayer`, 충격량 = 맞음 방향 × 충격량). 래그돌이 있으면 그 영역 뼈의 바디는 끈다(보이지 않는 바디가 남지 않게 하려는 것이다).
 *          4. 같은 오브젝트 외형(`CharacterAppearanceComponent`)의 표면 상태(머티리얼로 올라가는 그 한 벌)의 그 영역에서 `_severedSurfaceChannel` 을 1 로 설정한다.
 *             절단이 따로 표면 상태를 갖지 않는다(예전에는 아무 머티리얼에도 올라가지 않는 사본에 피를 적었다). 외형의 영역은 몸의 피팅 표 순서이므로
 *             `_regionTablePath` 와 같은 표여야 하고, 외형에 표면 상태가 없거나 영역 수가 다르면 오류로 알린다(데이터를 채운다 — 폴백 없음).
 *          조각은 `Debris` 층이라 움직이는 바디 · 래그돌과 부딪혀 시뮬레이션을 바꾼다. 그래서 상태(`serializeState`)에 셰이프와 자른 순간의 포즈를 싣고, 복원이 그 자리에서
 *          자른 차례로 다시 세운다(`Component::recordSpawnedChild` — 리플레이 키의 물리 상태가 그 바디를 (이 컴포넌트, 조각 칸 번호)로 짝짓는다). 조각 메시는 몸 메시가 선 뒤 같은 포즈로 다시 만든다.
 *          조각 바디 · 래그돌 · 피는 자른 그 호출에서 정해지고, 남은 몸과 조각의 메시는 워커에서 지어 몇 프레임 뒤에 함께 바꾼다(그동안은 자르기 전의 몸이 보인다). 결정적 실행은 그 자리에서 짓는다.
 *          1 의 용접 · 영역 매기기는 몸 메시가 정해질 때 워커가 영역마다 미리 해 둔다(`SkeletalDismembermentCutPlan`). 수십 ms 가 드는 일이라 게임 스레드는 하지 않는다.
 *          용접 번호는 `.mesh` 가 구워 온 표(피팅한 사본은 원본에서 옮겨 받은 것, `Mesh::getWeldTable`)를 쓰고, 부품을 합친 몸만 실행 중에 용접한다.
 *          계획이 아직 없거나 앞 절단의 메시를 짓는 중에 온 절단은 몇 프레임 줄을 선다(`_listPendingCut`). 결정적 실행과 리플레이는 기다리지 않고 그 자리에서 자른다(결과가 같다).
 *          잘린 몸이 새 메시를 받으면(옷 갈아입기 · 되돌리기) 워커가 모든 영역을 자르고, 그동안 몸을 숨긴다. 새 메시에는 잘린 팔이 다시 붙어 있기 때문이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct HitInfo;
    struct SkeletalDismembermentCutPlan;
    struct SkeletalDismembermentSeverBuild;
    class SpawnedChildKey;
    class Mesh;
    class SkeletalMeshComponent;
    class ValidationContext;

    /**
     * @class SkeletalDismembermentComponent
     * @brief 파일 머리말을 참고하세요. 같은 오브젝트의 `SkeletalMeshComponent`(스킨드 메시, 스켈레톤)를 씁니다.
     */
    REFLECT( Category = "Character", DisplayName = "Skeletal Dismemberment", Tooltip = "Severs body regions on fatal hits: hides the triangles, caps the cut and spawns a physics piece" )
    class SW_GAME_API SkeletalDismembermentComponent : public Component
    {
    public:
        REFLECT_BODY();
        static constexpr StateFormatDesc kStateFormat{ "SDMP" };

        /** @brief 떨어뜨린 조각 하나입니다. 상태 복원이 같은 바디로 다시 세울 값(셰이프 · 자른 순간의 포즈)을 함께 듭니다. */
        REFLECT( DevReflect )
        struct SeveredPiece
        {
            REFLECT_BODY( DevReflect );
            GameObjectHandle _object{};        ///< 세운 조각 오브젝트(세우지 못했으면 무효 — 차례는 그대로 둔다)
            hashed_string    _region{};        ///< 잘린 영역
            float3           _center{};        ///< 자른 순간의 무게중심(월드). 바디가 처음 서는 자리다
            vector<float3>   _listHullPoint{}; ///< 볼록 껍질 점(무게중심 기준)
            vector<float4x4> _listPalette{};   ///< 자른 순간의 스킨 팔레트. 되돌린 뒤 조각 메시를 같은 포즈로 다시 만든다
            float4x4         _unitWorld{};     ///< 자른 순간의 유닛 월드 행렬
        };

        /** @brief 받았지만 아직 자르지 않은 절단 하나입니다. 상태 칸(`_listPendingCut`)의 원소라 리플렉션 생성 코드가 보도록 공개한다. */
        REFLECT()
        struct PendingCut
        {
            REFLECT_BODY();
            PROPERTY()
            hashed_string _region{};
            PROPERTY()
            float3 _impulse{}; ///< 조각에 줄 충격량
        };

        explicit SkeletalDismembermentComponent( GameObject& owner );
        ~SkeletalDismembermentComponent() override = default;

        /** @brief `ComponentStateCodec` 계약입니다. 조각의 셰이프 · 포즈를 쓰고, 읽으면 조각을 그 자리에서 같은 차례로 다시 세웁니다(메시는 몸 메시가 선 뒤). */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        void onBeginPlay() override;
        /** @brief 되돌린 잘린 영역(`_listSeveredRegion`)이 있으면 몸 메시가 서는 대로 다시 자르고, 되돌린 조각의 메시를 만듭니다. 워커가 지은 메시가 끝났으면 걸고, 줄에 선 절단을 자릅니다. 그 밖에는 돌지 않습니다. */
        void onTick( TickContext& context ) override;
        /** @brief 떨어뜨린 조각을 지웁니다. 조각은 몸(시체)과 함께 사라진다 — 적을 걷는 게임(웨이브)에서 조각이 쌓이지 않는다(언리얼 고어 조각의 수명을 시체에 묶는 자리). */
        void onEndPlay() override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 풀 반환: 처음 자르기 전의 몸 메시를 유닛에 다시 걸고, 떨어뜨린 조각을 지우고, 잘린 영역 목록을 비웁니다.
         * @details 뗀 래그돌 바디는 래그돌 되돌리기가, 잘린 영역의 피는 외형 되돌리기(표면 상태)가 되돌린다 — 그 상태의 주인이다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 몸 영역 테이블 경로를 바꾸고 다시 읽습니다. */
        void setRegionTablePath( string_view path );
        /**
         * @brief 영역 하나를 자릅니다(게임 스레드, 틱 밖). 떨어진 조각에 @p impulse 를 줍니다. 몸과 조각의 메시는 뒤 프레임에 바뀝니다.
         * @details 자르기 계획이나 앞 절단의 메시를 워커가 짓는 중이면 끝난 뒤 프레임에 자른다. 그때까지 조각과 `getSeveredRegions` 에 없다.
         * @return 잘랐거나 줄에 섰으면 true, 자를 삼각형이 없거나(이미 잘렸거나 영역이 비었음) 유닛, 메시, 테이블이 없으면 false 를 반환합니다.
         */
        bool severRegion( const hashed_string& region, const float3& impulse );
        /** @brief 잘린 영역들입니다. 줄에 선 절단은 들지 않습니다. */
        const vector<hashed_string>& getSeveredRegions() const { return _listSeveredRegion; }
        /** @brief 띄운 조각들입니다(자른 순서). 이 컴포넌트가 끝날 때 함께 지운다. */
        const vector<SeveredPiece>& getPieces() const { return _listPiece; }

    protected:
        /** @brief 맞음 사건을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;

    private:
        /** @brief 치명 사건(`GameObjectEvents::_fatalHitReceived`)의 맞음이 잘라 낼 수 있는 영역의 뼈에 들면 그 영역을 자릅니다. */
        void handleFatalHit( const HitInfo& hit );
        /**
         * @brief 조각 @p inoutPiece 의 오브젝트(강체 · 숨긴 메시 컴포넌트)를 세우고 `_object` 에 적습니다. 메시는 `finishSeverBuilds` 가 걸고 보인다(되돌린 조각은 몸 메시가 선 뒤 `severCurrentMesh` 가 짓게 한다).
         * @details @p key 는 `_listPiece` 의 칸 번호다(리플레이 키의 짝 열쇠, `Component::recordSpawnedChild`).
         */
        void spawnPiece( SeveredPiece& inoutPiece, SpawnedChildKey key, const float3& impulse );
        /** @brief 유닛의 지금 몸을 영역마다 어떻게 자를지 워커에서 구하게 합니다(같은 몸의 계획이 있으면 나눠 쓴다). 결정적 실행이면 계획을 두지 않습니다. */
        void prepareCutPlan();
        /** @brief 줄에 선 절단을 준비된 만큼 온 차례로 자릅니다. */
        void severPendingRegions();
        /** @brief 지금 자를 수 있으면 true 입니다 — 앞 절단의 메시가 걸렸고 지금 몸의 계획이 섰다(결정적 실행 · 리플레이는 기다리지 않는다). 끝난 메시는 겁니다. */
        [[nodiscard]] bool pollCutReady();
        /** @brief 절단 하나를 지금 합니다 — 조각 바디 · 래그돌 · 피는 그 자리에서, 메시는 짓게 한다. 그 영역의 삼각형이 없으면 아무것도 하지 않습니다. */
        void severNow( const PendingCut& request );
        /** @brief 메시 짓기를 워커에 냅니다. 결정적 실행이면 그 자리에서 짓고 겁니다. 새 몸을 자르는 것이면 걸 때까지 @p unit 을 숨깁니다. */
        void launchSeverBuild( const shared_ptr<SkeletalDismembermentSeverBuild>& pBuild, SkeletalMeshComponent& unit );
        /** @brief 다 지은 메시를 유닛과 조각에 겁니다. @p bBuildNow 이면 짓는 중인 것도 그 자리에서 지어 겁니다. */
        void finishSeverBuilds( bool bBuildNow );
        /** @brief 숨김 작업은 포즈를 만들지 않아 프레임을 요구하지 않습니다. */
        bool isPhaseTaskRequestingFrame() const { return false; }
        /** @brief 새 몸을 자르는 중이 아니면 true 입니다. 몸 유닛이 그때까지 그리지 않습니다(`AnimationPhaseTaskTable::_assetsReady`). */
        bool isBodyReady() const;
        /** @brief 되돌릴 영역 · 짓는 메시 · 줄에 선 절단이 있을 때만 틱을 켭니다. */
        void refreshTicking();
        /**
         * @brief 유닛이 그릴 메시를 다시 정했습니다(의상 · 외형 조립) — 이미 자른(되돌린 것도) 영역을 새 메시에서도 자릅니다. 조각은 다시 띄우지 않습니다.
         * @details 자르기 전의 몸 메시(`_pIntactMesh`)도 새 메시가 된다 — 풀 반환이 옛 외형을 되돌려 걸지 않는다.
         */
        void handleSkinnedMeshResolved( const SkeletalMeshComponent& unit );
        void loadRegionTable();
        /** @brief 유닛이 지금 그리는 메시에서 잘린 영역을 모두 자르고, 메시가 없는 조각(되돌린 것)의 메시를 만들게 합니다(`launchSeverBuild`). 이미 이 컴포넌트가 건 메시거나 짓는 중이거나 스킨 메시가 없으면 그대로입니다. */
        void severCurrentMesh( SkeletalMeshComponent& unit );
        /** @brief 자른 영역의 래그돌 바디를 끄고 표면 상태에 피를 올립니다. */
        void applySeveredRegion( uint32 regionIndex );
        /** @brief 되돌린 영역들을 몸에 다시 적용합니다 — 메시 · 래그돌 바디 · 피(틱 밖). */
        void restoreSeveredRegions();
        /** @brief 떨어뜨린 조각 오브젝트를 모두 지웁니다. */
        void destroyPieces();
        /** @brief 영역 표의 영역들입니다. 표를 받지 못했으면 빈 목록입니다. */
        const vector<BodyRegionDef>& getRegions() const;
        /** @brief 뼈가 속한 영역 이름을 반환합니다(테이블의 본 목록 기준). 없으면 빈 이름입니다. */
        hashed_string findRegionOfBone( const hashed_string& bone ) const;
        /** @brief 이름의 영역 번호를 반환합니다(테이블 순서). 표가 없거나 영역이 없으면 없음입니다. */
        FUNCTION( TestCallable )
        optional<uint32> findRegionIndex( const hashed_string& region ) const;

    private:
        PROPERTY( Category = "Dismemberment", DisplayName = "Region Table", Tooltip = "Body regions (*.fit.xml <Region> rows, bone weights)" )
        AssetRef<FitTables> _regionTablePath;
        PROPERTY( Category = "Dismemberment", DisplayName = "Severable Regions", Tooltip = "Regions a fatal hit may cut off" )
        vector<hashed_string> _listSeverableRegion{};
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Layer", Tooltip = "Collision layer of the severed piece", NameSource = CollisionProfile )
        hashed_string _pieceLayer{ "Debris" };
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Material", Tooltip = "Physics material of the severed piece", NameSource = PhysicsMaterial )
        hashed_string _pieceMaterial{ "Flesh" };
        PROPERTY( Required, Category = "Dismemberment", DisplayName = "Severed Surface Channel", Tooltip = "Surface channel raised on the severed region" )
        hashed_string _severedSurfaceChannel{};
        PROPERTY( RuntimeState, Category = "Dismemberment", DisplayName = "Severed Regions", Tooltip = "Runtime: regions already cut off, in order" )
        vector<hashed_string> _listSeveredRegion{};
        PROPERTY( RuntimeState )
        vector<PendingCut> _listPendingCut{}; ///< 자르기를 기다리는 절단(온 차례)
        PROPERTY( Category = "Dismemberment", DisplayName = "Piece Mass", Min = 0.1, Units = kg )
        float32 _pieceMass{ 4.0f };

        PROPERTY( NoSave )
        uint8 _bTableLoaded : 1;
        PROPERTY( NoSave )
        uint8                     _bRestorePending : 1; ///< 되돌린 영역의 바디 · 피를 아직 적용하지 않았다
        SharedAssetRef<FitTables> _pRegionTable;        ///< 영역 표(공유 캐시의 한 벌). 받지 못했으면 nullptr
        PROPERTY( CustomSave )
        vector<SeveredPiece> _listPiece;
        Subscription         _fatalHitSubscription; ///< 치명 사건 구독(`handleFatalHit`)
        Subscription         _meshSubscription;     ///< 유닛 메시 사건 구독(`handleSkinnedMeshResolved`)
        PROPERTY( NoSave )
        shared_ptr<Mesh> _pIntactMesh; ///< 자르기 전의 지금 몸 메시(자른 적이 없거나 되돌린 영역을 아직 자르지 않았으면 nullptr) — 풀 반환이 다시 건다
        PROPERTY( NoSave )
        shared_ptr<Mesh> _pSeveredMesh; ///< 이 컴포넌트가 건 잘린 메시(유닛이 이것을 그리면 다시 자를 것이 없다)
        PROPERTY( NoSave )
        shared_ptr<SkeletalDismembermentCutPlan> _pCutPlan; ///< 지금 몸의 자르기 계획. 몸이 바뀌면 다시 구한다
        PROPERTY( NoSave )
        vector<shared_ptr<SkeletalDismembermentSeverBuild>> _listSeverBuild;       ///< 짓는 중이거나 걸기를 기다리는 메시. 새 절단은 비었을 때만 내고, 몸이 바뀌면 새 몸의 것이 더해진다
        Subscription                                        _bodyHoldRegistration; ///< 새 몸을 자르는 동안 유닛을 숨기는 단계 작업
    };
} // namespace sw
