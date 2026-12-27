#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmLifeGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/CropCatalog.h"
#include "Game/Framework/Kits/Genre/Simulation/Farming/FarmField.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeCareerComponent.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct FarmCropModel
     * @brief 작물 하나의 모델 표 한 줄입니다(밭 뷰의 PROPERTY — 씬 데이터). 표에 없는 작물은 기본 자라는 모델(잎)을 쓰고, 다 자라면 작물 색을 입는다.
     */
    REFLECT()
    struct FarmCropModel
    {
        REFLECT_BODY();
        PROPERTY( Tooltip = "Crop catalog id" )
        CatalogKey<CropDef> _cropID{};
        PROPERTY( Tooltip = "Model of the ready crop; empty keeps the growing model tinted with the crop colour" )
        AssetRef<MeshAssetFormat> _readyModel;
        PROPERTY( Tooltip = "Growing models by stage: the first for stages 0 and 1, then one per stage, the last repeats; empty uses the default growing models" )
        vector<AssetRef<MeshAssetFormat>> _listGrowingModel{};
    };

    /**
     * @class FarmFieldViewComponent
     * @brief 농장 생활 키트의 클라이언트 쪽인 밭의 모습입니다. 판이 열리면 칸마다 흙 · 작물 오브젝트(프리팹)를 세우고 그 모습(머티리얼 · 작물 모델 표)을 들며, 카메라 리그의 초점을 밭과 농부 사이에 둡니다. 플레이가 끝나면 칸을 걷습니다(`destroyViews`).
     * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_Farming`, 전용 서버는 짓지 않는다). 디렉터(`FarmGameModeComponent`)의 읽기 API(`getField` · `getPlayerPosition` · `getCropCatalog`)만 쓰고 규칙을 고치지 않는다.
     *          칸 오브젝트(흙 · 작물 프리팹)는 메시만 들고, 모습은 이 컴포넌트가 칸마다 맞춘다(칸마다 틱하는 컴포넌트를 두지 않는다). 모습은 상태에서 다시 세우는 것이라 상태에 싣지 않는다.
     *          다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다.
     */
    REFLECT( Category = "Farming", DisplayName = "Farm Field View",
             Tooltip = "Client side of a farm: spawns the soil and crop views of the field tiles and keeps the camera rig between the field and the farmer of the Farm Game Mode on the same object" )
    class FarmFieldViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kGrowthStageCount = 4.0f; ///< 자람 비율을 단계 0..4 로 나눈다(다 자람이 4)
        static constexpr float32 kGrowingScaleMin  = 0.7f; ///< 갓 심은 작물의 크기(다 자란 크기 대비) — 자라며 1 까지 커진다

        static MeshComponent* findMesh( GameObjectManager& manager, GameObjectHandle handle )
        {
            GameObject* const pObject = manager.resolveGameObject( handle );
            return pObject != nullptr ? pObject->getComponent<MeshComponent>() : nullptr;
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics; ///< 디렉터와 같은 그룹 — 카메라 디렉터(PostPhysics 틱 뒤)가 이번 프레임의 초점을 읽는다.

        explicit FarmFieldViewComponent( GameObject& owner );
        ~FarmFieldViewComponent() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 칸 오브젝트를 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 작물 하나의 다 자란 색 모습입니다. */
        struct CropVisual
        {
            hashed_string                _cropID{};
            shared_ptr<MaterialInstance> _instance{};
        };
        /** @brief 칸 하나에 세운 오브젝트와 지금 그린 작물입니다. 작물이 바뀐 칸만 메시를 다시 칠한다. */
        struct TileView
        {
            GameObjectHandle _soil{};
            GameObjectHandle _crop{};
            hashed_string    _shownCrop{};
            int32            _shownStage{ constant::invalid_index::kInt32 }; ///< 아직 그리지 않았으면 무효 값
            bool             _bShownReady{ false };
            bool             _bShownWithered{ false };
        };

    private:
        /** @brief 틱 뒤 게임 스레드: 판이 열렸으면 칸을 세우고(처음 · 걷은 뒤) 칸마다 모습을 맞추고 카메라 초점을 옮깁니다. */
        void updateView( GameObjectManager& manager, const FarmGameModeComponent& director );
        /**
         * @brief 칸마다 흙 모습을 입히고, 작물 단계 · 다 자람 · 시듦 · 작물이 바뀐 칸만 작물 메시를 다시 칠합니다.
         * @return 모든 칸을 맞췄으면 true. 모습이 아직 없는 칸이 있으면 false 라 다음 프레임에 다시 맞춘다.
         */
        bool syncTiles( GameObjectManager& manager, const FarmGameModeComponent& director );
        /** @return 맞췄으면 true. 모습이 아직 없으면 false. */
        bool syncCrop( GameObjectManager& manager, const FarmField& field, int32 x, int32 y, const FarmTile& tile, TileView& inoutView ) const;
        /** @brief 작물 모습입니다. 시든 것은 갈색이고, @p bCropColored 면 작물 색(제 모델이 없는 다 자란 작물), 아니면 정점 색 그대로(흰색)입니다. */
        const shared_ptr<MaterialInstance>& findCropVisual( const hashed_string& cropID, bool bWithered, bool bCropColored ) const;
        /** @brief 다 자란 작물이 따로 모델을 가졌으면 그 경로, 아니면 nullptr 입니다(자라는 모델에 작물 색을 입힌다). 표는 `_listCropModel` 이다. */
        const string* findReadyModel( const hashed_string& cropID ) const;
        /** @brief 자라는 중인 작물의 단계 @p stage 모델 경로입니다(작물 줄의 자라는 모델, 없으면 기본 자라는 모델). 칸을 세우기 전에 기본 목록이 비지 않았음을 확인했다. */
        const string& findGrowingModel( const hashed_string& cropID, int32 stage ) const;
        /** @brief 작물 모델 표(씬 데이터)가 디렉터의 카탈로그와 맞는지 봅니다. 다르면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateModels( const FarmGameModeComponent& director ) const;
        void               spawnField( GameObjectManager& manager, const FarmGameModeComponent& director );
        /** @brief 프리팹 하나를 스폰하고 걷을 목록에 넣습니다. 프리팹을 읽지 못하면 nullptr 입니다. */
        GameObject* spawnTile( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName );
        /** @brief 흙과 작물 모습 인스턴스, 작물 메시를 미리 로드합니다(뷰가 워커에서 파일을 읽지 않게 합니다). */
        void prepareLooks( const FarmGameModeComponent& director, Material* pSoilMaterial, Material* pCropMaterial );
        /** @brief 날 · 시각 · 기력 · 도구, 손에 든 것, 낚시 · 광산 상태를 HUD 세 줄에 넣습니다. */
        void updateHUD( const FarmGameModeComponent& director );
        /** @brief 카메라 리그의 초점을 밭 중심과 농부 사이에 넣습니다. */
        void updateCameraFocus( GameObjectManager& manager, const FarmGameModeComponent& director ) const;

    private:
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _soilPrefab;
        PROPERTY( Category = "Prefabs" )
        AssetRef<PrefabAsset> _cropPrefab;
        PROPERTY( Required, Category = "Look", DisplayName = "Grass Soil", Tooltip = "Tile colour before tilling" )
        SRGBColor _grassSoilColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Tilled Soil", Tooltip = "Tile colour once tilled" )
        SRGBColor _tilledSoilColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Watered Soil", Tooltip = "Tile colour once watered today" )
        SRGBColor _wateredSoilColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Withered Crop", Tooltip = "Crop colour once withered" )
        SRGBColor _witheredCropColor{};
        PROPERTY( Category = "Camera", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent that follows the farmer" )
        GameObjectHandle _cameraRig{};
        PROPERTY( Category = "Camera", DisplayName = "Camera Follow", Tooltip = "How far the camera focus moves from the field centre towards the farmer", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _cameraFollow{ 0.4f };
        PROPERTY( Category = "Crop Models", DisplayName = "Crop Models", Tooltip = "Ready and growing models per crop id" )
        vector<FarmCropModel> _listCropModel{};
        PROPERTY( Category = "Crop Models", DisplayName = "Default Growing Models",
                  Tooltip = "Growing models of crops without their own (the first for stages 0 and 1, then one per stage); required" )
        vector<AssetRef<MeshAssetFormat>> _listDefaultGrowingModel{};
        /**
         * @brief Kenney Nature Kit 모델은 키트 1 칸이 밭 1 칸이지만, 비스듬히 내려다보는 직교 카메라에서는 작물이 작아 보여 기본 1.6 배로 키운다(작물 폭 0.35 → 0.56 m).
         * @details 키트 모델의 바닥은 원점보다 0.05 아래다(Model Floor). 흙 윗면(Soil Top)에 얹을 때 배율만큼 올린다.
         */
        PROPERTY( Category = "Crop Models", DisplayName = "Model Scale", Tooltip = "Scale of the grown crop model", Min = 0.0 )
        float32 _modelScale{ 1.6f };
        PROPERTY( Category = "Crop Models", DisplayName = "Model Floor", Tooltip = "How far the kit model's base sits below its origin, per unit of scale", Min = 0.0, Units = m )
        float32 _modelFloor{ 0.05f };
        PROPERTY( Category = "Crop Models", DisplayName = "Soil Top", Tooltip = "Height of the soil block's top the crop stands on", Min = 0.0, Units = m )
        float32 _soilTop{ 0.08f };

        PROPERTY( Transient )
        vector<GameObjectHandle> _listTileObject; ///< 세운 칸 오브젝트(흙 · 작물) — 걷을 목록
        PROPERTY( Transient )
        vector<TileView> _listTileView; ///< 칸 번호(`GridTopology::toIndex`) 차례
        PROPERTY( Transient )
        MaterialTintCache _tintCache; ///< 흙과 작물 색(같은 색은 나눠 쓴다).
        PROPERTY( Transient )
        vector<CropVisual> _listCropVisual;
        PROPERTY( Transient )
        vector<MeshHandle> _listCropMesh; ///< 작물 모델 로드를 계속 쥔다(준비되면 메시를 참조한다 — 단계가 바뀔 때 뷰가 다시 읽지 않게 한다).
        PROPERTY( Transient )
        shared_ptr<MaterialInstance> _arrSoilLook[static_cast<size_t>( FarmSoilState::Count )];
        PROPERTY( Transient )
        shared_ptr<MaterialInstance> _plainCropLook;
        PROPERTY( Transient )
        shared_ptr<MaterialInstance> _witheredCropLook;
        PROPERTY( Transient )
        uint32 _shownRevision; ///< 칸을 맞춘 밭의 판(`FarmGameModeComponent::getFieldRevision`, 0 이면 아직)
        PROPERTY( Transient )
        uint8 _bSpawned : 1; ///< 칸 오브젝트가 서 있다
        PROPERTY( Transient )
        uint8                  _bRejected : 1; ///< 작물 모델 표가 틀려 세우지 않는다(`validateModels`)
        [[maybe_unused]] uint8 _reserved  : 6;
    };

    FarmFieldViewComponent::FarmFieldViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&FarmFieldViewComponent::updateView>() )
        , _listTileObject{}
        , _listTileView{}
        , _tintCache{}
        , _listCropVisual{}
        , _listCropMesh{}
        , _arrSoilLook{}
        , _plainCropLook{}
        , _witheredCropLook{}
        , _shownRevision{ 0 }
        , _bSpawned{ SW_FALSE }
        , _bRejected{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    FarmFieldViewComponent::~FarmFieldViewComponent() = default;

    void FarmFieldViewComponent::destroyViews( GameObjectManager& manager )
    {
        manager.destroyGameObjects( _listTileObject );
        _listTileObject.clear();
        _listTileView.clear();
        _shownRevision = 0;
        _bSpawned      = SW_FALSE;
    }

    const shared_ptr<MaterialInstance>& FarmFieldViewComponent::findCropVisual( const hashed_string& cropID, bool bWithered, bool bCropColored ) const
    {
        if ( bWithered )
            return _witheredCropLook;
        const CropVisual* pLook = bCropColored ? VectorUtil::findIf( _listCropVisual, [&cropID]( const CropVisual& look )
        { return look._cropID == cropID; } )
                                               : nullptr;
        return pLook != nullptr ? pLook->_instance : _plainCropLook;
    }

    const string* FarmFieldViewComponent::findReadyModel( const hashed_string& cropID ) const
    {
        const FarmCropModel* pModel = VectorUtil::findIf( _listCropModel, [&cropID]( const FarmCropModel& model )
        { return model._cropID.key() == cropID; } );
        return pModel != nullptr && pModel->_readyModel.empty() == false ? &pModel->_readyModel.path() : nullptr;
    }

    const string& FarmFieldViewComponent::findGrowingModel( const hashed_string& cropID, int32 stage ) const
    {
        const vector<AssetRef<MeshAssetFormat>>* pList = &_listDefaultGrowingModel;
        for ( const FarmCropModel& model : _listCropModel )
        {
            if ( model._cropID.key() == cropID && model._listGrowingModel.empty() == false )
                pList = &model._listGrowingModel;
        }
        // 첫 모델이 0 · 1 단계, 그다음부터 한 단계에 하나, 모자라면 마지막을 쓴다.
        const int32 index = MathUtil::clamp( stage - 1, 0, static_cast<int32>( pList->size() ) - 1 );
        return ( *pList )[static_cast<size_t>( index )].path();
    }

    void FarmFieldViewComponent::updateView( GameObjectManager& manager, const FarmGameModeComponent& director )
    {
        updateCameraFocus( manager, director );
        updateHUD( director );
        if ( _bRejected == SW_TRUE )
            return;
        if ( _bSpawned == SW_FALSE )
        {
            if ( validateModels( director ) == false )
            {
                _bRejected = SW_TRUE; // 씬 데이터가 틀렸다 — 오류는 한 번 남겼다
                return;
            }
            spawnField( manager, director );
            _bSpawned = SW_TRUE;
        }
        // 밭이 바뀐 판에만 칸을 맞춘다(칸마다 오브젝트 둘을 풀고 자람 비율을 매 프레임 다시 구하지 않는다). 못 맞춘 칸이 있으면 판을 남겨 다음 프레임에 다시 본다.
        if ( _shownRevision == director.getFieldRevision() )
            return;
        if ( syncTiles( manager, director ) )
            _shownRevision = director.getFieldRevision();
    }

    void FarmFieldViewComponent::updateHUD( const FarmGameModeComponent& director )
    {
        RunHUDViewModel&                hud    = ensureHUDViewModel<RunHUDViewModel>();
        const GameStateComponent* const pState = GameStateComponent::findOnOwner( director );
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 도구 이름은 열거자의 보일 글이다.
        vector<string> listStatus;
        if ( pState != nullptr )
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "Farming", "Clock" ).addInteger( "day", pState->getClock().getDay() + 1 ).addInteger( "hour", pState->getClock().getWholeHour() ).str() );
        listStatus.push_back( SW_LOCALIZED_MESSAGE( "Farming", "Stamina" ).addInteger( "stamina", director.getStamina() ).addKey( "tool", LocalizedText::makeEnumKey( director.getTool() ) ).str() );

        vector<string>                         listChoice;
        string                                 dialogue;
        const GameObject* const                pPlayer = director.findPlayerState();
        const LifeCareerComponent* const       pCareer = pPlayer != nullptr ? pPlayer->getComponent<LifeCareerComponent>() : nullptr;
        const FarmLifeGameModeComponent* const pLife   = director.getOwner().getComponent<FarmLifeGameModeComponent>();
        if ( pCareer != nullptr )
            listChoice.push_back( pCareer->makeSummary() );
        if ( pLife != nullptr )
        {
            const hashed_string held = pLife->getHeldItem();
            if ( held.empty() == false )
                listChoice.push_back( SW_LOCALIZED_MESSAGE( "Farming", "Held" ).addText( "item", held.c_str() ).addInteger( "count", pLife->findItemCount( held ) ).str() );
            // 입질은 1.5 초라 화면에 뜨지 않으면 챌 수 없다
            if ( pLife->getFishPhase() == TimedReactionPhase::Open )
                dialogue = SW_LOCKEYREF( "Farming", "Bite" );
            else if ( pLife->getFishPhase() == TimedReactionPhase::Waiting )
                dialogue = SW_LOCKEYREF( "Farming", "Fishing" );
            else if ( pLife->getMineFloor() > 0 )
                dialogue = SW_LOCALIZED_MESSAGE( "Farming", "MineFloor" ).addInteger( "floor", pLife->getMineFloor() ).str();
        }
        hud.setLines( LocalizedMessage::join( "  ", listStatus ), LocalizedMessage::join( "  ", listChoice ), dialogue );
    }

    bool FarmFieldViewComponent::syncTiles( GameObjectManager& manager, const FarmGameModeComponent& director )
    {
        const FarmField& field   = director.getField();
        bool             bSynced = true;
        for ( int32 y = 0; y < field.getHeight(); ++y )
        {
            for ( int32 x = 0; x < field.getWidth(); ++x )
            {
                const size_t    tileIndex = static_cast<size_t>( field.getTopology().toIndex( x, y ) );
                const FarmTile* pTile     = field.findTile( x, y );
                if ( pTile == nullptr || _listTileView.size() <= tileIndex )
                    continue; // 칸을 세운 뒤 밭이 커졌다 — 세운 칸만 맞춘다
                TileView&                           view      = _listTileView[tileIndex];
                MeshComponent* const                pSoilMesh = findMesh( manager, view._soil );
                const shared_ptr<MaterialInstance>& soilLook  = _arrSoilLook[static_cast<size_t>( pTile->getSoilState() )];
                if ( pSoilMesh != nullptr && soilLook != nullptr )
                    pSoilMesh->setMaterialInstance( soilLook ); // 같은 모습이면 메시가 거른다
                else
                    bSynced = false;
                bSynced = syncCrop( manager, field, x, y, *pTile, view ) && bSynced;
            }
        }
        return bSynced;
    }

    bool FarmFieldViewComponent::syncCrop( GameObjectManager& manager, const FarmField& field, int32 x, int32 y, const FarmTile& tile, TileView& inoutView ) const
    {
        MeshComponent* const pMesh = findMesh( manager, inoutView._crop );
        if ( pMesh == nullptr )
            return false;
        const float32 ratio      = field.computeGrowthRatio( x, y );
        const int32   stage      = static_cast<int32>( ratio * kGrowthStageCount );
        const bool    bReady     = tile._bReady != SW_FALSE;
        const bool    bWithered  = tile._bWithered != SW_FALSE;
        const bool    bUnchanged = inoutView._shownCrop == tile._cropID && inoutView._shownStage == stage && inoutView._bShownReady == bReady && inoutView._bShownWithered == bWithered;
        if ( bUnchanged )
            return true;
        if ( tile.hasCrop() )
        {
            // 모델은 단계마다 바꾸고(작물 모델 표), 색은 정점 색 그대로(흰 모습). 시든 작물은 갈색으로, 제 모델이 없는 작물은 다 자라면 잎에 작물 색을 입힌다.
            const string*                       pReadyModel = bReady ? findReadyModel( tile._cropID ) : nullptr;
            const string&                       model       = pReadyModel != nullptr ? *pReadyModel : findGrowingModel( tile._cropID, stage );
            const shared_ptr<MaterialInstance>& look        = findCropVisual( tile._cropID, bWithered, bReady && pReadyModel == nullptr );
            if ( look == nullptr )
                return false; // 모습을 아직 만들지 않았다 — 다음 프레임에 다시 본다
            const float32 size = _modelScale * ( bReady ? 1.0f : kGrowingScaleMin + ( 1.0f - kGrowingScaleMin ) * ratio );
            pMesh->setMeshID( model );
            pMesh->setMaterialInstance( look );
            pMesh->setLocalScale( float3{ size } );
            pMesh->setZeroOriginPosition( FarmGameModeComponent::computeTileCenter( x, y )._value + float3{ 0.0f, _soilTop + _modelFloor * size, 0.0f } );
        }
        pMesh->setVisible( tile.hasCrop() );
        inoutView._shownCrop      = tile._cropID;
        inoutView._shownStage     = stage;
        inoutView._bShownReady    = bReady;
        inoutView._bShownWithered = bWithered;
        return true;
    }

    bool FarmFieldViewComponent::validateModels( const FarmGameModeComponent& director ) const
    {
        // 작물 모델 표는 씬 데이터다. 기본 자라는 모델이 없으면 칸 뷰가 고를 모델이 없다 — 세우지 않는다.
        if ( _listDefaultGrowingModel.empty() )
        {
            SW_LOG_ERROR_ID( "FarmFieldView.DefaultGrowingModelsMissing", "[Farm] the field view's Default Growing Models is empty - the field is not shown" );
            return false;
        }
        for ( const FarmCropModel& model : _listCropModel )
        {
            if ( director.getCropCatalog().findCrop( model._cropID.key() ) == nullptr )
            {
                SW_LOG_ERROR_ID( "FarmFieldView.UnknownCropModel", "[Farm] the field view's Crop Models names crop '%#', which the game mode's crop catalog does not have - the field is not shown",
                                 model._cropID.c_str() );
                return false;
            }
        }
        return true;
    }

    void FarmFieldViewComponent::spawnField( GameObjectManager& manager, const FarmGameModeComponent& director )
    {
        // 타일마다 흙과 작물을 하나씩 둔다. 모습은 `syncTiles` 가 칸마다 맞춘다.
        const FarmField& field = director.getField();
        _listTileView.assign( static_cast<size_t>( field.getTopology().getCellCount() ), TileView{} );
        for ( int32 y = 0; y < field.getHeight(); ++y )
        {
            for ( int32 x = 0; x < field.getWidth(); ++x )
            {
                const int32  tileIndex = field.getTopology().toIndex( x, y );
                const float3 center    = manager.getWorldOrigin().toLocal( FarmGameModeComponent::computeTileCenter( x, y ) );
                GameObject*  pSoil     = spawnTile( manager, _soilPrefab, "FarmSoil" );
                GameObject*  pCrop     = spawnTile( manager, _cropPrefab, "FarmCrop" );
                if ( pSoil == nullptr || pCrop == nullptr )
                    continue;
                MeshComponent* pSoilMesh           = pSoil->getComponent<MeshComponent>();
                MeshComponent* pCropMesh           = pCrop->getComponent<MeshComponent>();
                const bool     bShouldPrepareLooks = _arrSoilLook[0] == nullptr && pSoilMesh != nullptr && pCropMesh != nullptr;
                if ( bShouldPrepareLooks )
                    prepareLooks( director, pSoilMesh->getMaterial(), pCropMesh->getMaterial() );
                if ( pSoilMesh != nullptr )
                    pSoilMesh->setLocalPosition( center + float3{ 0.0f, pSoilMesh->getLocalScale()._y * 0.5f, 0.0f } );
                if ( pCropMesh != nullptr )
                    pCropMesh->setLocalPosition( center );
                TileView& view = _listTileView[static_cast<size_t>( tileIndex )];
                view._soil     = pSoil->getHandle();
                view._crop     = pCrop->getHandle();
            }
        }
    }

    GameObject* FarmFieldViewComponent::spawnTile( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName )
    {
        if ( prefab.empty() )
            return nullptr;
        GameObject* const pObject = PrefabCache::spawnInScene( manager, prefab.path(), SpawnLifetime::Derived, pName );
        if ( pObject != nullptr )
            _listTileObject.push_back( pObject->getHandle() );
        return pObject;
    }

    void FarmFieldViewComponent::prepareLooks( const FarmGameModeComponent& director, Material* pSoilMaterial, Material* pCropMaterial )
    {
        static constexpr auto kSoilColorMember = EnumArray<FarmSoilState, SRGBColor FarmFieldViewComponent::*>::makeKeyed( {
            {  FarmSoilState::Grass,   &FarmFieldViewComponent::_grassSoilColor},
            { FarmSoilState::Tilled,  &FarmFieldViewComponent::_tilledSoilColor},
            {FarmSoilState::Watered, &FarmFieldViewComponent::_wateredSoilColor},
        } );
        for ( size_t soilState = 0; soilState < kSoilColorMember.size(); ++soilState )
        {
            _arrSoilLook[soilState] = _tintCache.acquire( pSoilMaterial, this->*kSoilColorMember.data()[soilState] );
        }
        _plainCropLook    = _tintCache.acquire( pCropMaterial, SRGBColor{} );
        _witheredCropLook = _tintCache.acquire( pCropMaterial, _witheredCropColor );
        _listCropVisual.clear();
        for ( const CropDef& crop : director.getCropCatalog().getCrops() )
        {
            CropVisual look;
            look._cropID   = crop._id;
            look._instance = _tintCache.acquire( pCropMaterial, crop._color );
            _listCropVisual.push_back( look );
        }
        _listCropMesh.clear();
        // 작물 모델 표(씬 데이터)의 모델을 모두 미리 잡는다.
        vector<string> listModelPath;
        for ( const AssetRef<MeshAssetFormat>& growing : _listDefaultGrowingModel )
        {
            listModelPath.push_back( growing.path() );
        }
        for ( const FarmCropModel& model : _listCropModel )
        {
            if ( model._readyModel.empty() == false )
                listModelPath.push_back( model._readyModel.path() );
            for ( const AssetRef<MeshAssetFormat>& growing : model._listGrowingModel )
            {
                listModelPath.push_back( growing.path() );
            }
        }
        // 게임 스레드가 디스크를 기다리지 않게 워커가 읽는다 — 미리 쥐는 것이 목적이라 지금 쓰지 않는다(뷰의 `MeshComponent` 가 같은 로드를 받는다).
        // 읽지 못한 모델은 캐시가 경로마다 한 번 경고한다.
        for ( const string& path : listModelPath )
        {
            _listCropMesh.push_back( MeshCache::request( path, MeshCPUAccess::ReleaseAfterUpload ) );
        }
    }

    void FarmFieldViewComponent::updateCameraFocus( GameObjectManager& manager, const FarmGameModeComponent& director ) const
    {
        // 비스듬히 내려다보는 직교 시점으로, 밭 중심과 농부 사이를 본다. 카메라 디렉터는 PostPhysics 틱 뒤에 이 초점을 읽고, 카메라 오브젝트에는 다른 쓰기가 없다.
        GameObject* const              pRigObject = manager.resolveGameObject( _cameraRig );
        CameraDirectorComponent* const pRig       = pRigObject != nullptr ? pRigObject->getComponent<CameraDirectorComponent>() : nullptr;
        if ( pRig == nullptr )
            return;
        const FarmField& field = director.getField();
        const float3     fieldCenter{ static_cast<float32>( field.getWidth() ) * 0.5f, 0.0f, static_cast<float32>( field.getHeight() ) * 0.5f };
        pRig->setFocusPoint( manager.getWorldOrigin().toLocal( fieldCenter + ( director.getPlayerPosition()._value - fieldCenter ) * _cameraFollow ) );
    }
} // namespace sw

#include "FarmFieldViewComponent.cpp.gen.inl"
