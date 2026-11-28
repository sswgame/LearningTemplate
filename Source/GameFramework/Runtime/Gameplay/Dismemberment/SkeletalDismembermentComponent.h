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
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Character/Fit/FitTables.h"
#include "Engine/Foundation/GameObjectHandle.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class CharacterSurfaceState;
    class Mesh;
    class SkeletalMeshComponent;
    class ValidationContext;
} // namespace sw

namespace sw
{
    /**
     * @class SkeletalDismembermentComponent
     * @brief 파일 머리말을 참고하세요. 같은 오브젝트의 `SkeletalMeshComponent`(스킨드 메시, 스켈레톤)를 씁니다.
     */
    REFLECT( Category = "Character", DisplayName = "Skeletal Dismemberment", Tooltip = "Severs body regions on fatal hits: hides the triangles, caps the cut and spawns a physics piece" )
    class SW_GF_API SkeletalDismembermentComponent : public Component
    {
    public:
        REFLECT_BODY();

        SkeletalDismembermentComponent();
        virtual ~SkeletalDismembermentComponent() override = default;

        void onBeginPlay() override;
        /** @brief 되돌린 잘린 영역(`_listSeveredRegion`)이 있으면 몸 메시가 서는 대로 다시 자릅니다(조각은 다시 떨어뜨리지 않는다). 그 뒤로는 할 일이 없습니다. */
        void onTick( TickContext& context ) override;
        /** @brief 떨어뜨린 조각을 지웁니다. 조각은 몸(시체)과 함께 사라진다 — 적을 걷는 게임(웨이브)에서 조각이 쌓이지 않는다(언리얼 고어 조각의 수명을 시체에 묶는 자리). */
        void onEndPlay() override;
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 맞음 사건을 구독합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /**
         * @brief 풀 반환: 처음 자르기 전의 몸 메시를 유닛에 다시 걸고, 떨어뜨린 조각을 지우고, 잘린 영역 목록을 비웁니다.
         * @details 뗀 래그돌 바디는 래그돌 되돌리기가, 잘린 영역의 피는 외형 되돌리기(표면 상태)가 되돌린다 — 그 상태의 주인이다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /** @brief 몸 영역 테이블 경로를 바꾸고 다시 읽습니다. */
        void setRegionTablePath( string_view path );
        /** @brief 잘라 낼 수 있는 영역 이름들을 정합니다. */
        void setSeverableRegions( const vector<hashed_string>& listRegion ) { _listSeverableRegion = listRegion; }
        /**
         * @brief 영역 하나를 자릅니다(게임 스레드, 틱 밖). 떨어진 조각에 @p impulse 를 줍니다.
         * @return 자른 삼각형이 없거나(이미 잘렸거나 영역이 비었음) 유닛, 메시, 테이블이 없으면 false 를 반환합니다.
         */
        bool severRegion( const hashed_string& region, const float3& impulse );
        /** @brief 뼈가 속한 영역 이름을 반환합니다(테이블의 본 목록 기준). 없으면 빈 이름입니다. */
        hashed_string findRegionOfBone( const hashed_string& bone ) const;
        /** @brief 잘린 영역들입니다. */
        const vector<hashed_string>& getSeveredRegions() const { return _listSeveredRegion; }
        /** @brief 띄운 조각 오브젝트들입니다(자른 순서). 이 컴포넌트가 끝날 때 함께 지운다. */
        const vector<GameObjectHandle>& getPieces() const { return _listPiece; }
        /** @brief 피를 올리는 표면 상태 — 같은 오브젝트 외형의 것입니다. 외형이 없거나 표면 상태가 꺼져 있으면 nullptr 입니다. */
        const CharacterSurfaceState* findSurfaceState() const;
        /** @brief 잘린 영역에 올리는 표면 채널 이름입니다. */
        const hashed_string& getSeveredSurfaceChannel() const { return _severedSurfaceChannel; }
        /** @brief 이름의 영역 번호를 반환합니다(테이블 순서). 표가 없거나 영역이 없으면 없음입니다. */
        optional<uint32> findRegionIndex( const hashed_string& region ) const;

    private:
        /** @brief `_pieceLayer` 가 물리 레이어 표에 있는지 봅니다(`PhysicsNameValidation`). */
        void validatePieceLayer( ValidationContext& context ) const;
        /** @brief `_pieceMaterial` 가 물리 재질 표에 있는지 봅니다(`PhysicsNameValidation`). */
        void validatePieceMaterial( ValidationContext& context ) const;

    private:
        /** @brief 치명 사건(`GameObjectEvents::_fatalHitReceived`)의 맞음이 잘라 낼 수 있는 영역의 뼈에 들면 그 영역을 자릅니다. */
        void handleFatalHit( const HitInfo& hit );
        /**
         * @brief 유닛이 그릴 메시를 다시 정했습니다(의상 · 외형 조립) — 이미 자른(되돌린 것도) 영역을 새 메시에서도 자릅니다. 조각은 다시 띄우지 않습니다.
         * @details 자르기 전의 몸 메시(`_pIntactMesh`)도 새 메시가 된다 — 풀 반환이 옛 외형을 되돌려 걸지 않는다.
         */
        void handleSkinnedMeshResolved( const SkeletalMeshComponent& unit );
        void loadRegionTable();
        /** @brief 유닛이 지금 그리는 메시에서 잘린 영역을 모두 자릅니다. 이미 이 컴포넌트가 건 메시거나 스킨 메시가 없으면 그대로입니다. */
        void severCurrentMesh( SkeletalMeshComponent& unit );
        /** @brief 자른 영역의 래그돌 바디를 끄고 표면 상태에 피를 올립니다. */
        void applySeveredRegion( uint32 regionIndex );
        /** @brief 되돌린 영역들을 몸에 다시 적용합니다 — 메시 · 래그돌 바디 · 피(틱 밖). */
        void restoreSeveredRegions();
        /** @brief 떨어뜨린 조각 오브젝트를 모두 지웁니다. */
        void destroyPieces();
        /** @brief 영역 표의 영역들입니다. 표를 받지 못했으면 빈 목록입니다. */
        const vector<BodyRegionDef>& getRegions() const;

        PROPERTY( Category = "Dismemberment", DisplayName = "Region Table", Tooltip = "Body regions (*.fit.xml <Region> rows, bone weights)" )
        AssetRef<FitTables> _regionTablePath;
        PROPERTY( Category = "Dismemberment", DisplayName = "Severable Regions", Tooltip = "Regions a fatal hit may cut off" )
        vector<hashed_string> _listSeverableRegion;
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Layer", Tooltip = "Collision layer of the severed piece", Validate = validatePieceLayer )
        hashed_string _pieceLayer{ "Debris" };
        PROPERTY( DefaultName, Category = "Dismemberment", DisplayName = "Piece Material", Tooltip = "Physics material of the severed piece", Validate = validatePieceMaterial )
        hashed_string _pieceMaterial{ "Flesh" };
        PROPERTY( Required, Category = "Dismemberment", DisplayName = "Severed Surface Channel", Tooltip = "Surface channel raised on the severed region" )
        hashed_string _severedSurfaceChannel;
        PROPERTY( Category = "Dismemberment", DisplayName = "Piece Mass", Min = 0.1, Units = kg )
        float32 _pieceMass;
        PROPERTY( RuntimeState, Category = "Dismemberment", DisplayName = "Severed Regions", Tooltip = "Runtime: regions already cut off, in order" )
        vector<hashed_string> _listSeveredRegion;

        SharedAssetRef<FitTables> _pRegionTable; ///< 영역 표(공유 캐시의 한 벌). 받지 못했으면 nullptr
        SW_TRANSIENT vector<GameObjectHandle> _listPiece;
        Subscription                          _fatalHitSubscription; ///< 치명 사건 구독(`handleFatalHit`)
        Subscription                          _meshSubscription;     ///< 유닛 메시 사건 구독(`handleSkinnedMeshResolved`)
        SW_TRANSIENT shared_ptr<Mesh> _pIntactMesh;                  ///< 자르기 전의 지금 몸 메시(자른 적이 없거나 되돌린 영역을 아직 자르지 않았으면 nullptr) — 풀 반환이 다시 건다
        SW_TRANSIENT shared_ptr<Mesh> _pSeveredMesh;                 ///< 이 컴포넌트가 건 잘린 메시(유닛이 이것을 그리면 다시 자를 것이 없다)
        SW_TRANSIENT bool             _bTableLoaded;
        SW_TRANSIENT bool             _bRestorePending; ///< 되돌린 영역의 바디 · 피를 아직 적용하지 않았다
    };
} // namespace sw
