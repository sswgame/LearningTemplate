#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/GameStateSnapshot.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/ObjectIDRemap.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDataLayerSubsystem.h"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

#include "Game/Framework/Runtime/Base/Flow/IContentConfiguration.h"
#include "Game/Framework/Runtime/Base/GameFrameworkSceneIterationAccess.h"
#include "Game/Framework/Runtime/Base/Save/ISnapshotFaultInjector.h"
#include "Game/Framework/Runtime/Base/Save/SaveEnvelope.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw
{
    /** @brief 다시 선 오브젝트 하나에 돌려줄 컴포넌트 상태입니다. */
    struct GameStateSnapshot::RestoredState
    {
        uint64        _objectID;
        vector<uint8> _bytes;
    };

    namespace
    {
        /**
         * @brief 파생 오브젝트 하나의 실행과 무관한 정체입니다(`Component::recordSpawnedChild`). id 는 둘 다 그 실행의 것입니다.
         * @details 자리는 (주인 오브젝트, 세운 컴포넌트의 차례, 차례 열쇠)다. 몸 상태가 다시 세운 몸을 찾는 열쇠(`SpawnedChildState::_key`)와 같다.
         */
        struct SpawnedChildID
        {
            uint64 _objectID{ 0 };
            uint64 _spawnerID{ 0 };      ///< 세운 주인 오브젝트
            uint64 _orderKey{ 0 };       ///< 세운 컴포넌트 안의 차례 열쇠(`SpawnedChildRecord::_key`, 저장 값)
            uint32 _componentIndex{ 0 }; ///< 주인 오브젝트 안에서 세운 컴포넌트의 차례

            /** @brief (주인, 컴포넌트 차례, 차례 열쇠, id) 차례입니다. 같은 자리끼리 붙는다. */
            static bool lessSlot( const SpawnedChildID& lhs, const SpawnedChildID& rhs )
            {
                if ( lhs._spawnerID != rhs._spawnerID )
                    return lhs._spawnerID < rhs._spawnerID;
                if ( lhs._componentIndex != rhs._componentIndex )
                    return lhs._componentIndex < rhs._componentIndex;
                if ( lhs._orderKey != rhs._orderKey )
                    return lhs._orderKey < rhs._orderKey;
                return lhs._objectID < rhs._objectID;
            }
            bool isSameSlot( const SpawnedChildID& other ) const
            {
                return _spawnerID == other._spawnerID && _componentIndex == other._componentIndex && _orderKey == other._orderKey;
            }
        };

        /** @brief 봉투 넷째 섹션(씬 몫)을 푼 것입니다. */
        struct ScenePart
        {
            vector<SceneDocument::StateReference> _listFileID;  ///< 찍은 오브젝트 id → 파일 id(`_objectID` 는 찍은 실행의 id)
            vector<SpawnedChildID>                _listDerived; ///< 찍을 때 살아 있던 파생 오브젝트의 정체(찍은 id 차례)
            SceneStreamingSubsystem::SaveState    _streaming;
            SceneDataLayerSubsystem::SaveState    _dataLayers;
            SceneSubLevelSubsystem::SaveState     _subLevels;
            double3                               _worldOrigin{}; ///< 씬 섹션 오브젝트의 자리가 기준한 월드 원점(`Scene::getWorldOrigin`) — 오브젝트를 만들기 전에 돌린다(셀 · 레이어 · 하위 레벨의 떠 둔 상태는 엔티티마다 원점을 든다)

            /** @brief 쓰기 · 읽기(검증 — 씬을 건드리지 않는다) 한 선언입니다. 잘렸거나 셀 · 레이어 · 하위 레벨 몫을 풀지 못하면 읽기가 진다. */
            SW_DECLARE_STATE_IO();
        };

        /** @brief 검증을 지난 스냅샷을 채우기 전에 씬을, 풀어 본 뒤에 검증 매니저를 비웁니다(프레임 밖). 다 비웠으면 true 입니다. */
        struct SnapshotSceneDestruction : private PassKeyAccess<ObjectDestructionKey>
        {
            [[nodiscard]] static bool run( GameObjectManager& manager, const FrameTimeBudget& budget ) { return manager.clear( makeKey(), budget ); }
        };

        struct GameStateSnapshotInternal
        {
            /**
             * @brief 스냅샷 봉투의 형식입니다.
             * @details 봉투 머리에 프로세스 토큰이 있고, 씬 섹션의 오브젝트마다 런타임 id 가 상태 앞에 실린다.
             *          섹션은 씬 오브젝트(오브젝트마다 정체 · 반사 상태 · 컴포넌트 상태), 파생의 리플렉션 상태, 씬 몫(늘 올라 있는 오브젝트의 파일 id · 스트리밍 셀 상태 · 데이터 레이어 상태) 셋이다.
             *          토큰이 지금 프로세스와 같으면(핫 리로드) id 를 복원하고, 다르면(다른 실행의 세이브 파일) id 를 읽고 버린다.
             *          다른 실행에서 나간 id 를 복원하면 이 실행에서 이미 나간 id 와 겹칠 수 있기 때문이다.
             *          머리의 씬 정체는 찍을 때 활성 씬의 GUID 참조(`AssetIndex::makeReferenceText`)다 — 읽을 때 지금 경로로 풀고, 지금 활성 씬과 다르면 섞지 않고 거절한다.
             *          옛 판은 슬롯에서 읽은 자리가 형식의 단계로 한 번 올린다(`upgradeEnvelope`).
             */
            static constexpr StateFormatDesc kFormat{ "SWST" };

            /**
             * @brief @p object 를 씬 섹션에 싣는지 봅니다. 상태 뜨기와 섹션 쓰기가 같은 대상을 고르게 한다.
             * @details 실행 중에 세운 파생 오브젝트(`isTransient`)는 세운 쪽이 다시 세우고 그 상태는 주인의 기록에 든다. 스트리밍 셀 · 데이터 레이어 묶음 · 하위 레벨에 든 오브젝트는
             *          씬 몫에 따로 싣는다 — 여기에 실으면 복원 뒤 그 묶음이 다시 지을 때 겹친다.
             */
            static bool isInSceneSection( const GameObject& object, const Scene::PartMembership& partMembership )
            {
                return object.isTransient() == false && partMembership.findInChain( &object ) == nullptr;
            }

            /** @brief 봉투 머리(매직 · 판 뒤의 칸)입니다. */
            struct Header
            {
                uint64        _processToken{ 0 }; ///< 찍은 프로세스의 토큰 — 같으면 id 를 복원한다
                string        _sceneID;           ///< 찍을 때 활성 씬의 지금 에셋 id(읽을 때 GUID 를 푼다 — 씬이 없었으면 빈 글)
                string        _contentText;       ///< 찍을 때 콘텐츠 구성(켠 모드) 글
                vector<uint8> _minigameBytes;     ///< 찍을 때의 미니게임 칸 스택(`MinigameStack::writeSaveState`, 밖이면 빈 바이트)
                vector<uint8> _worldBytes;        ///< 찍을 때의 월드 이동 상태(`WorldSubsystem::writeSaveState`, 없으면 빈 바이트)
                float64       _playTime{ 0.0 };   ///< 찍을 때까지의 플레이 시간(초)
                uint64        _savedTime{ 0 };    ///< 찍은 벽시계 시각(UTC 유닉스 밀리초)
            };

            /**
             * @brief @p pInBuffer 의 머리를 읽어 @p outHeader 를 채우고 @p arch 를 섹션 앞에 둡니다. 머리가 없거나 판이 다르거나 잘렸으면 false 입니다(머리 · 판은 까닭을 남긴다).
             * @details 봉투 읽기와 머리만 읽기(`readSaveHeader`)가 같은 길을 쓴다 — 머리 형식을 두 곳에서 따로 읽지 않는다.
             */
            static bool readHeader( const void* pInBuffer, uint32 size, Archive& arch, Header& outHeader )
            {
                const bool bHasHead = pInBuffer != nullptr && size >= sizeof( uint32 );
                if ( bHasHead == false || arch.readFormatHeader( kFormat, "state snapshot" ) == false )
                    return false;
                arch >> outHeader._processToken;
                const string  sceneReference = arch.readString();
                string        contentText    = arch.readString();
                vector<uint8> minigameBytes;
                vector<uint8> worldBytes;
                const bool    bSections = arch.isError() == false && arch.readSection( minigameBytes ) && arch.readSection( worldBytes );
                if ( bSections == false )
                    return false;
                arch >> outHeader._playTime >> outHeader._savedTime;
                if ( arch.isError() || MathUtil::isFinite( outHeader._playTime ) == false )
                    return false;
                expected<AssetReferenceTarget> scene = AssetIndex::readReferenceText( sceneReference );
                if ( scene.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "GameStateSnapshot.SceneNotInIndex", "This save was made in scene '%#', which is %# - it is not loaded", sceneReference.c_str(), scene.error().message() );
                    return false;
                }
                outHeader._sceneID       = std::move( scene->_path );
                outHeader._contentText   = std::move( contentText );
                outHeader._minigameBytes = std::move( minigameBytes );
                outHeader._worldBytes    = std::move( worldBytes );
                return true;
            }

            /** @brief `readHeader` 가 읽은 @p header 를 밖에 내주는 꼴로 옮깁니다. */
            static GameStateSnapshot::SaveHeader makeSaveHeader( Header&& header )
            {
                return GameStateSnapshot::SaveHeader{ std::move( header._sceneID ), std::move( header._minigameBytes ), std::move( header._worldBytes ), header._playTime,
                                                      UnixMilliseconds{ static_cast<int64>( header._savedTime ) }, header._processToken == ObjectStateSerializer::getProcessToken() };
            }

            /** @brief 지금 활성 씬 · 콘텐츠 구성으로 @p purpose 목적의 머리를 만듭니다. 벽시계(`_savedTime`)는 세이브만 채운다 — 리플레이 키 · 미니게임 스냅숏은 같은 상태면 같은 바이트여야 키끼리 견줄 수 있다. */
            static Header makeHeader( SerializePurpose purpose, float64 playTime, const vector<uint8>& minigameBytes, const vector<uint8>& worldBytes )
            {
                Header header;
                header._processToken                        = ObjectStateSerializer::getProcessToken();
                header._sceneID                             = GameStateSnapshot::findActiveSceneID(); // 읽는 쪽이 같은 씬 위인지 봉투를 풀기 전에 본다(씬이 없으면 빈 글)
                const IContentConfiguration* const pContent = findContent();
                header._contentText                         = pContent != nullptr ? pContent->makeContentConfigText() : string{}; // 켠 모드 — 읽는 쪽이 같은 구성인지 풀기 전에 본다
                header._minigameBytes                       = minigameBytes;                                                      // 읽는 쪽이 씬을 열기 전에 켠다(미니게임 밖이면 빈 섹션)
                header._worldBytes                          = worldBytes;
                header._playTime                            = playTime; // 불러오기 목록이 머리만 읽고, 불러오면 그 시간부터 이어 센다
                header._savedTime                           = purpose == SerializePurpose::SaveGame ? static_cast<uint64>( DeterministicRunUtil::nowUnixMilliseconds().count() ) : 0;
                return header;
            }

            /**
             * @brief @p header 를 @p arch 에 머리 차례대로 씁니다 — 머리 칸 차례의 정본은 `readHeader` 와 이 함수 한 쌍이다(봉투를 잘라 붙이는 곳은 없다).
             * @details 씬 정체는 GUID 참조 글로, 콘텐츠 구성 글 · 미니게임 칸은 읽는 쪽이 봉투를 풀기 전에 본다. 벽시계(`_savedTime`)는 세이브만 채운다(호출자가 정한다).
             */
            static void writeHeader( Archive& arch, const Header& header )
            {
                arch.writeFormatHeader( kFormat );
                arch << header._processToken;
                arch.writeString( AssetIndex::makeIndexedReferenceText( header._sceneID ) );
                arch.writeString( header._contentText );
                arch.writeSection( header._minigameBytes.data(), header._minigameBytes.size() );
                arch.writeSection( header._worldBytes.data(), header._worldBytes.size() );
                arch << header._playTime << header._savedTime;
            }

            /**
             * @brief 세이브 머리의 씬 정체 @p savedSceneID 가 지금 활성 씬과 같은지 봅니다. 아니면 까닭을 오류로 남기고 false 입니다.
             * @details 복원은 활성 씬을 비우고 채우므로, 다른 씬(타이틀 · 다른 맵) 위에서 풀면 그 씬에 다른 맵의 오브젝트가 선다. 언리얼 게임은 세이브에 맵 이름을 적고
             *          `OpenLevel` 뒤에 적용한다 — 슬롯 불러오기는 `GameInstance` 가 머리(`readSaveHeader`)를 보고 그 씬을 먼저 연다. 여기는 그 흐름을 거치지 않은 읽기의 마지막 막기다.
             */
            static bool validateScene( const string& savedSceneID, const string& activeSceneID )
            {
                if ( savedSceneID == activeSceneID )
                    return true;
                SW_LOG_ERROR_ID( "GameStateSnapshot.SceneMismatch", "This save was made in scene '%#' but the active scene is '%#' - open that scene before loading it",
                                 savedSceneID.c_str(), activeSceneID.c_str() );
                return false;
            }

            /** @brief 지금 실행의 콘텐츠 구성(`IContentConfiguration`)입니다. 걸린 것이 없으면 nullptr(구성 없음)입니다. */
            static const IContentConfiguration* findContent() { return GameInstanceSubsystem::findSubsystem<IContentConfiguration>(); }

            /**
             * @brief 세이브 머리의 콘텐츠 구성 글 @p savedText 를 지금 구성으로 읽어도 되는지 봅니다. 아니면 까닭을 오류로 남기고 false 입니다.
             * @details 머리는 신뢰하지 않는 파일의 글이다. 구성이 없는 실행이 모드를 켠 세이브를 받으면 없는 에셋을 가리키게 되므로 거절한다(빈 글이면 늘 받는다 —
             *          모드 없는 세이브는 모드를 켠 실행에서도 읽힌다, 새 모드는 내용을 더할 뿐이다).
             */
            static bool validateContent( const string& savedText )
            {
                const IContentConfiguration* const pContent = findContent();
                if ( pContent != nullptr )
                    return pContent->validateSaveCompatible( savedText );
                if ( savedText.empty() )
                    return true;
                SW_LOG_ERROR_ID( "GameStateSnapshot.SaveNeedsContent", "This save was made with content '%#' (mods) but this run has no content configuration - start with the same mods to load it",
                                 savedText.c_str() );
                return false;
            }

            /**
             * @brief 적힌 파생(`SpawnedChildRegistry::collectAll`) 모두에 (주인 오브젝트, 세운 컴포넌트의 차례, 차례 열쇠)를 매겨 @p outListDerived 에 채웁니다(먼저 비운다).
             * @details 바디 유무로 거르지 않는다. 물리 말고도 내비 군중 · 애니메이션이 씬 서브시스템 상태를 오브젝트 id 로 싣는다(아레나 유닛 몸은 바디 없이 군중 에이전트를 든다).
             *          자리 열쇠라 복원이 다시 세우지 않은 효과는 짝이 없을 뿐 다른 파생의 짝을 밀지 않는다. 결과는 `SpawnedChildID::lessSlot` 차례다.
             */
            static void collectDerivedIdentity( const GameObjectManager& manager, vector<SpawnedChildID>& outListDerived )
            {
                outListDerived.clear();
                vector<SpawnedChildRecord> listRecord;
                manager.getSpawnedChildren().collectAll( listRecord );
                for ( const SpawnedChildRecord& record : listRecord )
                {
                    const GameObject* const pDerived = manager.resolveGameObject( record._object );
                    const Component* const  pSpawner = manager.resolveComponent( record._spawner );
                    const GameObject* const pOwner   = pSpawner != nullptr ? &pSpawner->getOwner() : nullptr;
                    if ( pDerived == nullptr || pOwner == nullptr )
                        continue;
                    uint32 componentIndex = 0;
                    for ( const Component* pComponent : pOwner->getComponents() )
                    {
                        if ( pComponent == pSpawner )
                            break;
                        ++componentIndex;
                    }
                    outListDerived.push_back( SpawnedChildID{ pDerived->getObjectID(), pOwner->getObjectID(), record._key.getValue(), componentIndex } );
                }
                VectorUtil::sort( outListDerived, &SpawnedChildID::lessSlot );
            }

            /**
             * @brief 씬 몫을 @p arch 에 덧붙입니다. 살아 있는 오브젝트의 파일 id 와 스트리밍 셀 · 레이어 · 하위 레벨 상태입니다. 씬이 없으면 아무것도 쓰지 않습니다.
             * @details 파일 id 표는 셀 · 레이어 상태를 뜬 뒤에 모은다. 뜨기(`Scene::captureCellNodes`)가 id 없는 셀 오브젝트에 파일 id 를 주므로 먼저 모으면 그 오브젝트가 빠진다.
             *          씬 섹션 밖 오브젝트(셀 · 레이어)도 실어 두면, 되돌릴 때 다시 지은 셀 오브젝트의 새 id 를 파일 id 로 찾아 리플레이 키의 물리 상태를 짝짓는다.
             */
            [[nodiscard]] static bool write( SceneIterationKey key, SerializePurpose purpose, const Scene* pScene, Archive& arch )
            {
                GameObjectManager* const pManager = Scene::findObjectManager( pScene );
                if ( pManager == nullptr )
                    return true; // 씬이 없으면 몫도 없다(빈 섹션). 쓰기 실패가 아니다
                ScenePart part;
                // 한 몫이라도 컴포넌트 상태를 못 떴으면 몫을 비워 두지 않고 실패로 돌려준다(이유는 코덱이 알렸다) — 일부만 뜬 셀 · 레이어 · 하위 레벨이 세이브 · 리플레이 키로 나가지 않게.
                const bool bPartCaptured = pManager->getSubsystem<SceneStreamingSubsystem>().getHostGrid().captureSaveState( part._streaming ) && pManager->getSubsystem<SceneDataLayerSubsystem>().captureSaveState( part._dataLayers ) &&
                                           pManager->getSubsystem<SceneSubLevelSubsystem>().captureSaveState( part._subLevels, purpose );
                if ( bPartCaptured == false )
                    return false;

                pManager->forEachGameObject( key, [pScene, &part]( const GameObject* pObject )
                {
                    const uint64 fileID = pScene->findFileID( pObject->getObjectID() );
                    if ( fileID != 0 )
                        part._listFileID.push_back( SceneDocument::StateReference{ pObject->getObjectID(), fileID } );
                } );
                // 같은 상태면 같은 바이트여야 키끼리 견줄 수 있어 순회 차례 대신 id 차례로 적는다.
                VectorUtil::sort( part._listFileID, []( const SceneDocument::StateReference& lhs, const SceneDocument::StateReference& rhs )
                { return lhs._objectID < rhs._objectID; } );
                // 파생 오브젝트는 씬 섹션에 없다. 주인 안의 자리를 적어 두면 복원이 주인이 다시 세운 것과 짝짓는다(`mapDerived`).
                // 주인이 파생이어도 적는다(플레이어가 세운 몸의 외형 부품). 복원이 그 주인을 먼저 짝지은 뒤 찾는다.
                collectDerivedIdentity( *pManager, part._listDerived );
                VectorUtil::sort( part._listDerived, []( const SpawnedChildID& lhs, const SpawnedChildID& rhs )
                { return lhs._objectID < rhs._objectID; } );
                part._worldOrigin = pScene->getWorldOrigin();

                // 쓰기 아카이브가 오류면(길이 한도) 몫을 비우지 않고 실패로 돌려준다. 빈 몫은 읽는 쪽이 "몫 없음" 으로 받아 파일 id · 스트리밍 셀 · 레이어 · 하위 레벨을 조용히 잃는다.
                StateIO::writeObject( part, arch );
                return arch.isOk();
            }

            /** @brief `write` 의 짝입니다(검증 — 씬을 건드리지 않는다). 잘렸거나 셀 상태를 풀지 못하면 false 입니다. */
            [[nodiscard]] static bool read( const vector<uint8>& bytes, ScenePart& outPart )
            {
                Archive arch( bytes.data(), bytes.size() );
                return outPart.readState( arch );
            }

            /**
             * @brief 씬 서브시스템 하나의 세이브 몫을 섹션 하나로 쓰거나 읽습니다. 읽기는 그 서브시스템의 읽기 입구(@p read — 오류 로그 · 풀리지 않는 하위 레벨 빼기)를 지난다.
             */
            template <typename TState>
            static void serializeSubsystemPart( StateIO& io, TState& inoutState, bool ( *read )( const uint8*, size_t, TState& ) )
            {
                if ( io.isWriting() )
                {
                    Archive&     arch         = io.getArchive();
                    const uint64 lengthOffset = arch.beginSection();
                    inoutState.writeState( arch );
                    arch.endSection( lengthOffset );
                    return;
                }
                vector<uint8> bytes;
                if ( io.validate( io.getArchive().readSection( bytes ) ) )
                    io.validate( read( bytes.data(), bytes.size(), inoutState ) );
            }

            /**
             * @brief 교체한 활성 씬에 씬 몫을 얹습니다. 다시 만든 오브젝트에 파일 id 를 다시 붙이고(@p mapObjectID 찍은 id → 이번 id) 셀 · 레이어에 세이브의 상태를 얹습니다.
             * @details 셀 · 레이어 · 하위 레벨 상태는 @p inoutPart 에서 옮겨 가고 파일 id 표는 남는다(`restoreHeldContent` 가 쓴다).
             */
            static void apply( Scene& scene, ScenePart& inoutPart, const unordered_map<uint64, uint64>& mapObjectID )
            {
                vector<SceneDocument::StateReference> listFileID;
                listFileID.reserve( inoutPart._listFileID.size() );
                for ( const SceneDocument::StateReference& entry : inoutPart._listFileID )
                {
                    const auto liveIt = mapObjectID.find( entry._objectID );
                    if ( liveIt != mapObjectID.end() )
                        listFileID.push_back( SceneDocument::StateReference{ liveIt->second, entry._fileID } );
                }
                scene.rebindRestoredFileIDs( listFileID );
                // 켜진 레이어가 먼저다. 스트리밍 셀 조각도 레이어로 오른다.
                scene.getObjectManager()->getSubsystem<SceneDataLayerSubsystem>().applySaveState( std::move( inoutPart._dataLayers ) );
                scene.getObjectManager()->getSubsystem<SceneStreamingSubsystem>().getHostGrid().applySaveState( std::move( inoutPart._streaming ) );
                scene.getObjectManager()->getSubsystem<SceneSubLevelSubsystem>().applySaveState( scene, std::move( inoutPart._subLevels ) );
            }

            /**
             * @brief 찍을 때 올라 있던 레이어 묶음 · 스트리밍 셀 · 하위 레벨을 지금 짓고, 그 오브젝트의 찍은 id → 이번 id 를 @p inoutMapObjectID 에 더합니다.
             * @details 다음 갱신에 맡기면 셀 · 하위 레벨이 프레임 끝(`DestroyPost`)에 서서, 그 앞의 물리 스텝이 그 바디 없이 돌고 리플레이 키의 물리 상태도 그 바디를 짝짓지 못한다.
             *          짝 열쇠는 파일 id 하나다. 씬의 파일 id 표가 셀 · 레이어 · 하위 레벨을 통틀어 오브젝트마다 하나라 셀 좌표를 함께 들 까닭이 없다.
             *          읽는 중에 찍힌 하위 레벨은 문서 읽기를 여기서 기다린다(복원은 이미 멈춤 자리라 한 번 기다리는 편이 짝 없는 바디보다 낫다).
             */
            static void restoreHeldContent( Scene& scene, const vector<SceneDocument::StateReference>& listSavedFileID, unordered_map<uint64, uint64>& inoutMapObjectID )
            {
                GameObjectManager& manager = *scene.getObjectManager();
                manager.getSubsystem<SceneDataLayerSubsystem>().update( GameSeconds{ 0.0f } ); // `applySaveState` 가 다시 지으라고 표시한 묶음을 다음 프레임 대신 지금 짓는다
                manager.getSubsystem<SceneStreamingSubsystem>().getHostGrid().instantiateRestoredCells();
                manager.getSubsystem<SceneSubLevelSubsystem>().instantiateRestoredSubLevels();
                for ( const SceneDocument::StateReference& entry : listSavedFileID )
                {
                    if ( ContainerUtil::contains( inoutMapObjectID, entry._objectID ) )
                        continue;
                    const uint64 liveObjectID = scene.findObjectIDByFileID( entry._fileID );
                    if ( liveObjectID != 0 )
                        inoutMapObjectID.emplace( entry._objectID, liveObjectID );
                }
            }

            /**
             * @brief 주인이 상태 복원 안에서 다시 세운 파생 오브젝트를 같은 자리(`SpawnedChildID`)로 찾아 찍은 id → 이번 id 를 @p inoutMapObjectID 에 더합니다. 주인까지 모두 선 뒤에 부릅니다.
             * @details 주인이 그 자리에서 다시 세우지 않은 파생은 짝이 없다. 그 바디가 리플레이 키의 물리 상태에 있으면 물리 복원이 까닭을 남기고 거절한다.
             *          한 자리에 둘 이상이 섰으면(같은 열쇠로 세운 효과) 어느 것이 어느 것인지 몰라 짝짓지 않는다.
             *          주인도 파생이면 그 주인이 앞 바퀴에서 짝지어진 뒤에 찾는다. 한 바퀴에 하나도 줄지 않으면 남은 것은 주인이 없다.
             */
            static void mapDerived( const GameObjectManager& manager, const vector<SpawnedChildID>& listDerived, unordered_map<uint64, uint64>& inoutMapObjectID )
            {
                vector<SpawnedChildID> listLive;
                collectDerivedIdentity( manager, listLive );
                vector<SpawnedChildID> listSaved = listDerived;
                VectorUtil::sort( listSaved, &SpawnedChildID::lessSlot );
                vector<const SpawnedChildID*> listPending;
                for ( size_t index = 0; index < listSaved.size(); ++index )
                {
                    const bool bShared = ( index > 0 && listSaved[index - 1].isSameSlot( listSaved[index] ) ) ||
                                         ( index + 1 < listSaved.size() && listSaved[index + 1].isSameSlot( listSaved[index] ) );
                    if ( bShared == false )
                        listPending.push_back( &listSaved[index] );
                }
                bool bProgress = true;
                while ( bProgress && listPending.empty() == false )
                {
                    bProgress = false;
                    for ( size_t index = 0; index < listPending.size(); )
                    {
                        const SpawnedChildID& entry     = *listPending[index];
                        const auto            spawnerIt = inoutMapObjectID.find( entry._spawnerID );
                        if ( spawnerIt == inoutMapObjectID.end() )
                        {
                            ++index;
                            continue;
                        }
                        SpawnedChildID slot = entry;
                        slot._spawnerID     = spawnerIt->second;
                        slot._objectID      = 0; // 같은 자리의 첫 원소 앞
                        const auto liveIt   = std::lower_bound( listLive.begin(), listLive.end(), slot, &SpawnedChildID::lessSlot );
                        const bool bSingle  = liveIt != listLive.end() && liveIt->isSameSlot( slot ) && ( liveIt + 1 == listLive.end() || ( liveIt + 1 )->isSameSlot( slot ) == false );
                        if ( bSingle )
                            inoutMapObjectID.emplace( entry._objectID, liveIt->_objectID );
                        listPending[index] = listPending.back(); // 짝이 있든 없든 주인을 본 항목은 끝났다
                        listPending.pop_back();
                        bProgress = true;
                    }
                }
            }

            /**
             * @brief 개발 구성의 결함 주입이 교체 단계를 지게 하라는지 봅니다(`ISnapshotFaultInjector` — 배포는 창구가 없어 늘 false).
             * @details 깨진 복원 뒤 세이브 막기 · 씬 다시 열기를 시나리오가 밟는 길이다. 런타임은 창구만 묻고 테스트 변수는 개발 전용 모듈(`Dev/Game` — GameFrameworkDev)이 든다.
             */
            static bool shouldBreakReplace()
            {
                const ISnapshotFaultInjector* const pFaultInjector = ISnapshotFaultInjector::find();
                return pFaultInjector != nullptr && pFaultInjector->shouldBreakReplace();
            }
        };

        void ScenePart::serializeState( StateIO& io )
        {
            io.list( _listFileID, sizeof( uint64 ) * 2, [&io]( SceneDocument::StateReference& entry )
            {
                io.value( entry._objectID );
                io.value( entry._fileID );
            } );
            io.value( _worldOrigin._x );
            io.value( _worldOrigin._y );
            io.value( _worldOrigin._z );
            GameStateSnapshotInternal::serializeSubsystemPart( io, _streaming, &SceneStreamingSubsystem::readSaveState );
            GameStateSnapshotInternal::serializeSubsystemPart( io, _dataLayers, &SceneDataLayerSubsystem::readSaveState );
            GameStateSnapshotInternal::serializeSubsystemPart( io, _subLevels, &SceneSubLevelSubsystem::readSaveState );
            io.list( _listDerived, sizeof( uint64 ) * 3 + sizeof( uint32 ), [&io]( SpawnedChildID& entry )
            {
                io.value( entry._objectID );
                io.value( entry._spawnerID );
                io.value( entry._orderKey );
                io.value( entry._componentIndex );
            } );
            io.end();
        }

    } // namespace

    /**
     * @brief 씬 섹션을 오브젝트 매니저 하나에 오브젝트마다 나눠 만들고 읽는 읽기입니다.
     * @details 매니저를 비우지 않는다 — 검증은 분리된 매니저에, 교체는 부르는 쪽이 비운 활성 매니저에 푼다. 바이트와 매니저는 다 읽을 때까지 살아 있어야 한다.
     */
    struct GameStateSnapshot::ObjectRead
    {
        ByteReader                    _reader;
        ObjectStateBatch              _batch;
        vector<RestoredState>         _listState;   ///< 오브젝트마다 실린 컴포넌트 상태 — 모두 선 뒤 부르는 쪽이 돌려준다(`ComponentStateCodec::restoreObject`)
        unordered_map<uint64, uint64> _mapObjectID; ///< 저장된 오브젝트 id → 다시 만든 오브젝트 id(복원하면 같은 값 — 씬 몫의 파일 id 를 다시 붙인다)
        GameObjectManager&            _manager;
        uint32                        _count;       ///< 섹션이 말한 오브젝트 수
        uint32                        _objectIndex; ///< 다음에 읽을 차례
        SerializePurpose              _purpose;
        GameObjectFormat              _format;
        uint8                         _bFailed : 1; ///< 하나라도 읽거나 잇지 못했다. 나머지는 읽지 않는다

        ObjectRead( SerializePurpose purpose, const vector<uint8>& bytes, GameObjectFormat format, GameObjectManager& manager )
            : _reader{ bytes.data(), bytes.size() }
            , _batch{ format == GameObjectFormat::RestoreIdentity ? ObjectIDSpace::Live : ObjectIDSpace::Saved }
            , _listState{}
            , _mapObjectID{}
            , _manager{ manager }
            , _count{ _reader.readUint32() }
            , _objectIndex{ 0 }
            , _purpose{ purpose }
            , _format{ format }
            , _bFailed{ SW_FALSE }
        {
            if ( _reader.hasFailed() )
                _bFailed = SW_TRUE;
            // 파일이 말한 개수를 그대로 잡아 두지 않는다. 오브젝트 하나는 적어도 길이 4바이트를
            // 쓰므로, 남은 바이트 / 4 보다 많은 오브젝트는 어떤 스냅샷에도 있을 수 없다. 읽기는
            // 잘린 데이터에서 어차피 멈추지만, 그 전에 이 `reserve` 가 먼저 터진다. `count` 가
            // 40억이면 이 한 줄이 수십 기가를 요구한다. `SceneDocument::readBinary` 가 같은 이유로
            // 같은 계산을 한다.
            constexpr size_t kMinBytesPerObject  = sizeof( uint32 );
            const size_t     maxPossibleObject   = _reader.getRemainingByteCount() / kMinBytesPerObject;
            const size_t     reservedObjectCount = MathUtil::min( static_cast<size_t>( _count ), maxPossibleObject );
            _mapObjectID.reserve( reservedObjectCount ); // 오브젝트마다 맵 칸을 늘리며 다시 해시하지 않는다
            _listState.reserve( reservedObjectCount );
        }
        /** @brief 다 잇지 못한 채 버려지면(활성 씬이 바뀜 · 인스턴스가 내려감) 배치도 버립니다. 다 이은 배치에는 할 일이 없습니다. */
        ~ObjectRead() { _batch.abandon(); }

        ObjectRead( const ObjectRead& )            = delete;
        ObjectRead& operator=( const ObjectRead& ) = delete;

        /** @brief 시작한 @p budget 이 닳을 때까지 읽고 잇습니다. 다 했거나 졌으면 true 이고(`_bFailed` 를 본다) 남았으면 false 입니다. */
        [[nodiscard]] bool advance( const FrameTimeBudget& budget )
        {
            // 모든 게임오브젝트를 만들고 읽은 뒤에 묶음이 계층을 한 번에 잇는다.
            // 같은 프로세스의 스냅샷이면 원래 id 로 만들고 컴포넌트 id 도 복원한다.
            // 부착은 상태의 부착 필드(부모의 id 와 컴포넌트 키)로 잇는다. 부모 이름으로 찾아 부모의 primary 에 붙이면
            // 부모보다 먼저 읽힌 소켓 자식(손에 든 무기)이 몸통으로 옮겨 가므로 깨진다.
            // 다른 실행의 세이브는 id 를 복원하지 않고, 스트림에 적힌 그때의 id 로 묶음 안에서 부모를 찾는다.
            // 하나라도 못 읽으면 실패다. 읽기를 멈추고도 이어 가면 검증이 지나가 활성 씬이 못 읽은 오브젝트부터 뒤가 사라진 채 교체된다.
            while ( _bFailed == SW_FALSE && _objectIndex < _count )
            {
                if ( readObject() )
                    ++_objectIndex;
                else
                    _bFailed = SW_TRUE;
                if ( budget.isExhausted() )
                    return false;
            }
            // 씬 계층 구조(부모와 소켓)를 한 번에 잇는다. 자식이 부모보다 먼저 읽혔어도 부모를 찾을 수 있다.
            // 옮기지 못한 핸들 PROPERTY(다른 실행의 세이브)는 로드 오류다 — 비우고 이어 가면 값이 조용히 사라진다.
            if ( _batch.advanceFinish( budget ) == false )
                return false;
            if ( _batch.finish() == false )
                _bFailed = SW_TRUE;

            // 복원된 모든 오브젝트의 월드 매트릭스를 강제로 동기화한다.
            _manager.flushSceneTransforms();
            if ( _bFailed == SW_TRUE )
                SW_LOG_ERROR_ID( "GameStateSnapshot.SceneRestoreStoppedAfter", "Scene restore stopped after %# of %# objects", _objectIndex, _count );
            return true;
        }

    private:
        /** @brief 오브젝트 하나를 만들고 정체 · 반사 상태 · 컴포넌트 상태를 읽습니다. 못 읽으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool readObject()
        {
            const bool     bRestoreIdentity = _format == GameObjectFormat::RestoreIdentity;
            ObjectIdentity identity;
            // 오브젝트 직렬화기는 바이트 자리를 받아 읽은 수를 돌려준다 — 지금 자리를 넘기고 읽은 만큼 건너뛴다.
            const size_t identityBytes = ObjectStateSerializer::readIdentity( _reader.readView( 0 ), _reader.getRemainingByteCount(), identity );
            if ( identityBytes == 0 )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.FailedReadObjectIdentity", "Failed to read object identity at index %#", _objectIndex );
                return false;
            }
            (void)_reader.readView( identityBytes ); // 위에서 읽은 만큼 건너뛴다

            GameObject* const pSavedObject = bRestoreIdentity ? _manager.createGameObjectWithID( hashed_string( GameObject::kDefaultName ), identity._objectID )
                                                              : _manager.createGameObject( hashed_string( GameObject::kDefaultName ) );
            ObjectLoadContext context{ _purpose, bRestoreIdentity ? &identity : nullptr };
            context._pBatch        = &_batch;
            context._savedID       = identity._objectID;
            const size_t readBytes = ObjectStateSerializer::load( pSavedObject, _reader.readView( 0 ), _reader.getRemainingByteCount(), context );
            if ( readBytes == 0 )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.FailedLoadBinaryObject", "Failed to load binary object state at index %#", _objectIndex );
                _manager.destroyGameObject( pSavedObject ); // 읽지 못한 자리에 빈 오브젝트를 남기지 않는다.
                return false;
            }
            _mapObjectID[identity._objectID] = pSavedObject->getObjectID();
            (void)_reader.readView( readBytes ); // 읽은 만큼 건너뛴다 — 넘치면 아래 `hasFailed` 가 본다
            vector<uint8> state = _reader.readByteVector();
            if ( _reader.hasFailed() )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.FailedReadComponentStates", "Failed to read component states at index %#", _objectIndex );
                return false;
            }
            if ( state.empty() == false )
                _listState.push_back( RestoredState{ pSavedObject->getObjectID(), std::move( state ) } );
            return true;
        }
    };

    /**
     * @brief 봉투 읽기 하나의 진행입니다. 한 번에 읽기(`readEnvelope`)와 나눠 읽기(`advanceRestore`)가 같은 단계를 돕니다.
     * @details 두 단계다. 검증(`RestoreStep::Replace` 앞)은 분리된 사본에 풀어 보고, 교체는 검증을 지난 봉투만 씬을 비우고 채운다. 같은 바이트 · 같은 코드라 교체에서 지는 것은 검증이 못 본 결함이다 — 씬이 깨졌다고 알린다.
     *          구간 `GT.Game.restore.*` 은 허브 복귀(미니게임 나오기)의 복원 봉우리를 검증 · 교체 · 상태 · 시작으로 가른다.
     */
    struct GameStateSnapshot::RestoreProgress
    {
        GameStateSnapshotInternal::Header _header;
        ScenePart                         _scenePart;
        vector<uint8>                     _sceneBytes;    ///< 씬 섹션(없으면 씬 없이 찍은 봉투)
        vector<uint8>                     _stateBytes;    ///< 파생의 리플렉션 상태 섹션
        unique_ptr<GameObjectManager>     _pProbeManager; ///< 씬 섹션을 풀어 보는 분리된 매니저
        unique_ptr<ObjectRead>            _pObjectRead;   ///< 지금 읽는 씬 오브젝트. 매니저를 빌리므로 `_pProbeManager` 보다 먼저 진다
        vector<RestoredState>             _listState;     ///< 활성 씬에 다시 선 오브젝트에 돌려줄 컴포넌트 상태
        unordered_map<uint64, uint64>     _mapObjectID;   ///< 찍은 오브젝트 id → 이번 id
        shared_ptr<ObjectIDRemap>         _pRemap;        ///< 다른 실행의 세이브면 컴포넌트 상태 바이트의 id 를 옮길 표
        const TypeInfo*                   _pStateType;
        void*                             _pStateInstance;
        Scene*                            _pPartScene;  ///< 씬 몫을 얹은 활성 씬. 활성 씬이 바뀌면 잇지 않는다(`findRestorePurpose`)
        size_t                            _stateCursor; ///< 다음에 돌려줄 `_listState` 자리
        uint64                            _sceneSerial; ///< 시작할 때 활성 씬의 핸들 번호(씬이 없으면 0)
        optional<SnapshotRestoreFailure>  _failure;     ///< 졌으면 그 까닭
        SerializePurpose                  _purpose;
        RestoreStep                       _step;
        uint8                             _bSameProcess : 1; ///< 이 실행이 찍은 봉투다. 원래 id 를 되살린다
        uint8                             _bDispatching : 1; ///< 시작 바퀴 하나를 도는 중이다. 대기 오브젝트 병합은 바퀴 머리에서만 한다
        uint8                             _bStarted     : 1; ///< 이번 시작 바퀴가 하나라도 시작했다. 그러면 한 바퀴 더 돈다

        RestoreProgress( SerializePurpose purpose, const TypeInfo* pStateType, void* pStateInstance )
            : _header{}
            , _scenePart{}
            , _sceneBytes{}
            , _stateBytes{}
            , _pProbeManager{}
            , _pObjectRead{}
            , _listState{}
            , _mapObjectID{}
            , _pRemap{}
            , _pStateType{ pStateType }
            , _pStateInstance{ pStateInstance }
            , _pPartScene{ nullptr }
            , _stateCursor{ 0 }
            , _sceneSerial{ findActiveSceneSerial() }
            , _failure{}
            , _purpose{ purpose }
            , _step{ RestoreStep::ProbeObjects }
            , _bSameProcess{ SW_FALSE }
            , _bDispatching{ SW_FALSE }
            , _bStarted{ SW_FALSE }
        {
        }

        /** @brief 활성 씬의 핸들 번호입니다. 씬이 없으면 0 입니다. */
        static uint64 findActiveSceneSerial()
        {
            const Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
            return pScene != nullptr ? pScene->getHandleSerial() : 0;
        }

        /** @brief 봉투의 머리와 섹션을 모두 읽습니다. 못 읽었거나 지금 씬 · 콘텐츠와 맞지 않으면 바로 졌다고 적습니다. */
        void open( const void* pInBuffer, uint32 size )
        {
            if ( readSections( pInBuffer, size ) == false )
                fail( SnapshotRestoreFailure::Rejected );
        }

        /** @brief 시작한 @p budget 이 닳을 때까지 단계를 돕니다. 끝났거나 졌으면 true 입니다(`_failure` 를 본다). */
        [[nodiscard]] bool advance( const FrameTimeBudget& budget )
        {
            while ( _step != RestoreStep::Done )
            {
                if ( advanceStep( budget ) == false )
                    return false;
                if ( _step != RestoreStep::Done && budget.isExhausted() )
                    return false;
            }
            return true;
        }

    private:
        void fail( SnapshotRestoreFailure failure )
        {
            _failure = failure;
            _step    = RestoreStep::Done;
        }

        bool hasReflectedState() const { return _stateBytes.empty() == false && _pStateType != nullptr && _pStateInstance != nullptr; }

        /** @brief 섹션 셋(씬 오브젝트 · 파생의 리플렉션 상태 · 씬 몫)을 모두 읽습니다. 푸는 것은 그 뒤다 — 끝이 잘린 봉투가 씬을 비운 뒤에 지지 않게 한다. */
        [[nodiscard]] bool readSections( const void* pInBuffer, uint32 size )
        {
            Archive arch( static_cast<const uint8*>( pInBuffer ), size );
            if ( GameStateSnapshotInternal::readHeader( pInBuffer, size, arch, _header ) == false )
                return false;
            if ( GameStateSnapshotInternal::validateContent( _header._contentText ) == false ||
                 GameStateSnapshotInternal::validateScene( _header._sceneID, findActiveSceneID() ) == false )
                return false;
            _bSameProcess = _header._processToken == ObjectStateSerializer::getProcessToken() ? SW_TRUE : SW_FALSE;

            vector<uint8> bytesScenePart;
            const bool    bSectionsRead = arch.readSection( _sceneBytes ) && arch.readSection( _stateBytes ) && arch.readSection( bytesScenePart ) && arch.isError() == false;
            if ( bSectionsRead == false )
                return false;
            if ( bytesScenePart.empty() || GameStateSnapshotInternal::read( bytesScenePart, _scenePart ) )
                return true;
            SW_LOG_ERROR_ID( "GameStateSnapshot.ScenePartNotRead", "State snapshot scene part (file ids, streaming cells) could not be read - the save is not used" );
            return false;
        }

        /** @brief 지금 단계를 잇습니다. 다 했으면 다음 단계로 옮기고 true, 예산이 닳아 남았으면 false 입니다. */
        [[nodiscard]] bool advanceStep( const FrameTimeBudget& budget )
        {
            switch ( _step )
            {
                case RestoreStep::ProbeObjects:
                {
                    return probeObjects( budget );
                }
                case RestoreStep::ReleaseProbe:
                {
                    return releaseProbe( budget );
                }
                case RestoreStep::ProbeState:
                {
                    probeState();
                    break;
                }
                case RestoreStep::Replace:
                {
                    replaceScene();
                    break;
                }
                case RestoreStep::Objects:
                {
                    return readObjects( budget );
                }
                case RestoreStep::ScenePart:
                {
                    applyScenePart();
                    break;
                }
                case RestoreStep::ReflectedState:
                {
                    readReflectedState();
                    break;
                }
                case RestoreStep::ComponentStates:
                {
                    return restoreComponentStates( budget );
                }
                case RestoreStep::HeldContent:
                {
                    restoreHeldContent();
                    break;
                }
                case RestoreStep::BeginPlay:
                {
                    return beginPlay( budget );
                }
                case RestoreStep::Derived:
                {
                    if ( _pPartScene != nullptr )
                        GameStateSnapshotInternal::mapDerived( *_pPartScene->getObjectManager(), _scenePart._listDerived, _mapObjectID );
                    _step = RestoreStep::Done;
                    break;
                }
                case RestoreStep::Done:
                {
                    break;
                }
            }
            return true;
        }

        [[nodiscard]] bool probeObjects( const FrameTimeBudget& budget )
        {
            if ( _sceneBytes.empty() )
            {
                _step = RestoreStep::ProbeState;
                return true;
            }
            // 분리된 매니저 — 같은 엔진 서비스를 받되 활성 씬과 오브젝트를 나누지 않는다(프리팹 원형이 쓰는 손수 만든 매니저와 같다). 풀어 본 것은 다음 단계가 버린다.
            SW_PROFILE_SCOPE( "GT.Game.restore.probe" );
            // 씬 밖 매니저(훅 없음)라 풀어 본 오브젝트의 등록 · 로드 뒤 처리 훅(메시 · 머티리얼 요청, 물리 · 내비 등록)을 부르지 않는다 — 버릴 사본이 그 일을 두 번 하게 하지 않는다.
            // 하위 구간은 짓기(씬 서브시스템 생성 · 시작) · 풀기 · 버리기를 가른다. 매니저는 오브젝트 풀 · id 표를 매니저마다 들어 산 매니저로 옮기지 못한다(`GameObjectManager::State`).
            if ( _pProbeManager == nullptr )
            {
                SW_PROFILE_SCOPE( "GT.Game.restore.probe.manager" );
                GameObjectManager* const pLiveManager = game::ActiveSceneUtil::findActiveObjectManager();
                if ( pLiveManager == nullptr )
                {
                    SW_LOG_ERROR_ID( "GameStateSnapshot.NoActiveSceneForObjects", "State snapshot carries scene objects but there is no active scene to restore them into" );
                    fail( SnapshotRestoreFailure::Rejected );
                    return true;
                }
                _pProbeManager = make_unique<GameObjectManager>( pLiveManager->getSceneEngineSubsystems(), GameObjectManager::TransientTag{} );
                _pObjectRead   = makeObjectRead( *_pProbeManager );
                if ( budget.isExhausted() )
                    return false;
            }
            SW_PROFILE_SCOPE( "GT.Game.restore.probe.read" );
            if ( _pObjectRead->advance( budget ) == false )
                return false;
            _step = RestoreStep::ReleaseProbe;
            return true;
        }

        [[nodiscard]] bool releaseProbe( const FrameTimeBudget& budget )
        {
            SW_PROFILE_SCOPE( "GT.Game.restore.probe" );
            SW_PROFILE_SCOPE( "GT.Game.restore.probe.release" );
            if ( SnapshotSceneDestruction::run( *_pProbeManager, budget ) == false )
                return false;
            const bool bProbeFailed = _pObjectRead->_bFailed == SW_TRUE;
            _pObjectRead.reset();
            _pProbeManager.reset();
            _step = RestoreStep::ProbeState;
            if ( bProbeFailed )
                fail( SnapshotRestoreFailure::Rejected );
            return true;
        }

        void probeState()
        {
            _step = RestoreStep::Replace;
            if ( hasReflectedState() == false )
                return;
            // 상태 인스턴스에 바로 풀면 반쯤 덮인 채 진다 — 새 사본에 먼저 풀어 본다.
            const ReflectedInstance probe = ReflectedInstance::create( *_pStateType );
            if ( probe.isValid() == false )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.StateTypeNotConstructible", "State type '%#' cannot be default-constructed, so the save cannot be checked before it is applied",
                                 _pStateType->_name.c_str() );
                fail( SnapshotRestoreFailure::Rejected );
                return;
            }
            if ( deserializeState( probe.get() ) == false )
                fail( SnapshotRestoreFailure::Rejected );
        }

        void replaceScene()
        {
            if ( _sceneBytes.empty() )
            {
                _step = RestoreStep::ReflectedState;
                return;
            }
            SW_PROFILE_SCOPE( "GT.Game.restore.objects" );
            GameObjectManager& liveManager = *game::ActiveSceneUtil::findActiveObjectManager();
            // 비우면 스트리밍 셀이 문서 내용으로 돌아간다(월드는 남는다). 오브젝트를 다시 만든 뒤 씬 몫을 얹고, 찍을 때 올라 있던 셀은 `restoreHeldContent` 가 세이브의 상태로 짓는다.
            // shortcut: 활성 씬은 한 번에 비운다. 비우기의 첫머리가 계층 · 프레임 시스템 · id 표를 비우는데 이 씬은 그려지고 있어, 나누면 반쯤 비운 씬을 그린다. 이 봉우리가 재서 1 ms 를 넘으면 복원할 씬의 문서 오브젝트를 짓지 않고 여는 길을 만든다.
            (void)SnapshotSceneDestruction::run( liveManager, FrameTimeBudget{} );
            Scene* const pActiveScene = game::ActiveSceneUtil::findActiveScene();
            const bool   bActiveScene = pActiveScene != nullptr && pActiveScene->getObjectManager() == &liveManager;
            // 씬이 활성이 된 자리(`SceneSubsystem::onSceneActivated`)에서 부른 복원은 그 씬이 시작하기 앞이다 — 비운 매니저를 여기서 시작시켜 되살린 컴포넌트가 아래 시작 줄에 서게 한다.
            // 문서 내용은 시작한 적 없이 지워졌다. 씬 매니저가 뒤에 시작시키면 파생 몸이 읽은 상태(`GameObjectManager::dispatchPendingBeginPlay`)를 받지 못한다.
            const SceneSubsystem* const pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
            const bool                  bStartEmptied = bActiveScene && pSceneManager != nullptr && pSceneManager->isWorldPlaying() && liveManager.hasBegunPlay() == false;
            if ( bStartEmptied )
                liveManager.beginPlay();
            // 씬 섹션의 오브젝트는 저장 때의 원점 기준 자리다 — 만들기 전에 그 원점으로 돌린다. 뒤에 돌리면 등록하며 절대 자리를 재는 컴포넌트(내비 장애물 · 링크)가 지금 원점으로 잰다.
            if ( bActiveScene )
            {
                pActiveScene->restoreWorldOrigin( _scenePart._worldOrigin );
                _pPartScene = pActiveScene;
            }
            if ( GameStateSnapshotInternal::shouldBreakReplace() )
            {
                fail( SnapshotRestoreFailure::SceneBroken );
                return;
            }
            _pObjectRead = makeObjectRead( liveManager );
            _step        = RestoreStep::Objects;
        }

        [[nodiscard]] bool readObjects( const FrameTimeBudget& budget )
        {
            SW_PROFILE_SCOPE( "GT.Game.restore.objects" );
            if ( _pObjectRead->advance( budget ) == false )
                return false;
            if ( _pObjectRead->_bFailed == SW_TRUE )
            {
                fail( SnapshotRestoreFailure::SceneBroken );
                return true;
            }
            _listState   = std::move( _pObjectRead->_listState );
            _mapObjectID = std::move( _pObjectRead->_mapObjectID );
            _pObjectRead.reset();
            _step = RestoreStep::ScenePart;
            return true;
        }

        void applyScenePart()
        {
            SW_PROFILE_SCOPE( "GT.Game.restore.objects" );
            if ( _pPartScene != nullptr )
                GameStateSnapshotInternal::apply( *_pPartScene, _scenePart, _mapObjectID );
            _step = RestoreStep::ReflectedState;
        }

        void readReflectedState()
        {
            _step = RestoreStep::ComponentStates;
            if ( hasReflectedState() && deserializeState( _pStateInstance ) == false )
                fail( SnapshotRestoreFailure::SceneBroken );
        }

        /** @brief 모든 오브젝트와 씬 몫이 선 뒤 컴포넌트 상태를 돌려줍니다 — 코덱이 셀 · 레이어 · 씬 전환과 같은 길로 짝짓는다(지역 id 키라 다른 실행의 세이브도 그대로다). */
        [[nodiscard]] bool restoreComponentStates( const FrameTimeBudget& budget )
        {
            SW_PROFILE_SCOPE( "GT.Game.restore.state" );
            // 다른 실행의 세이브는 id 가 새로 매겨져, 컴포넌트 상태 바이트의 raw 오브젝트 id 를 지금 id 로 옮긴다.
            // shortcut: 여기 표는 씬 섹션 오브젝트만 짝이 있어, 그 상태가 가리키던 셀 · 레이어 · 파생 오브젝트 참조는 0 이 된다. 필요해지면 씬 섹션 상태도 대상의 파일 id 를 함께 싣는다.
            //           셀 · 레이어 · 하위 레벨 오브젝트의 상태는 씬 오브젝트마다 제 표를 든다(`Scene::restoreComponentStates`).
            if ( _bSameProcess == SW_FALSE && _pRemap == nullptr )
            {
                _pRemap               = make_shared<ObjectIDRemap>();
                _pRemap->_mapObjectID = _mapObjectID;
            }
            while ( _stateCursor < _listState.size() )
            {
                const RestoredState& state   = _listState[_stateCursor];
                GameObject* const    pObject = game::ActiveSceneUtil::findActiveObjectManager()->findGameObjectByID( state._objectID );
                ++_stateCursor;
                if ( pObject != nullptr )
                    ComponentStateCodec::restoreObject( *pObject, state._bytes, _pRemap );
                if ( budget.isExhausted() )
                    return false;
            }
            _step = RestoreStep::HeldContent;
            return true;
        }

        void restoreHeldContent()
        {
            SW_PROFILE_SCOPE( "GT.Game.restore.state" );
            // 셀 · 레이어 · 하위 레벨 오브젝트는 씬 섹션 오브젝트의 상태까지 선 뒤에 짓는다(다음 갱신이 짓던 차례와 같다).
            if ( _pPartScene != nullptr )
                GameStateSnapshotInternal::restoreHeldContent( *_pPartScene, _scenePart._listFileID, _mapObjectID );
            _step = RestoreStep::BeginPlay;
        }

        /**
         * @brief 다시 세운 컴포넌트를 다음 프레임의 시작 단계(병합 → onBeginPlay)를 기다리지 않고 시작합니다.
         * @details 시작에서 파생 오브젝트를 세우는 주인(외형 부품 · 미니게임 포털)이 상태를 받은 뒤 바로 세워야 `mapDerived` 가 짝짓는다. 뒤에 서면 리플레이 키의 물리 상태가 그 바디를 찾지 못한다.
         *          시작이 세운 파생의 컴포넌트도 줄을 선다(플레이어가 세운 몸 → 그 몸의 외형이 세운 부품). 시작할 것이 없을 때까지 돈다.
         */
        [[nodiscard]] bool beginPlay( const FrameTimeBudget& budget )
        {
            if ( _sceneBytes.empty() )
            {
                _step = RestoreStep::Derived;
                return true;
            }
            SW_PROFILE_SCOPE( "GT.Game.restore.beginPlay" ); // 입구 스포너가 다시 세우는 몫이 여기 든다
            // 하위 구간: 병합(계층 활성 맞추기)과 시작(onBeginPlay · 파생 스폰 · 동기 프리팹 로드)을 가른다 — 고칠 몫을 재고 고른다.
            GameObjectManager& liveManager = *game::ActiveSceneUtil::findActiveObjectManager();
            if ( _bDispatching == SW_FALSE )
            {
                SW_PROFILE_SCOPE( "GT.Game.restore.beginPlay.merge" );
                liveManager.mergePendingAdds();
                _bDispatching = SW_TRUE;
                _bStarted     = SW_FALSE;
            }
            {
                SW_PROFILE_SCOPE( "GT.Game.restore.beginPlay.dispatch" );
                bool       bStarted    = _bStarted == SW_TRUE;
                const bool bDispatched = liveManager.dispatchPendingBeginPlay( budget, bStarted );
                _bStarted              = bStarted ? SW_TRUE : SW_FALSE;
                if ( bDispatched == false )
                    return false;
            }
            _bDispatching = SW_FALSE;
            if ( _bStarted == SW_TRUE )
                return true; // 단계를 바꾸지 않는다 — 한 바퀴 더 돈다
            // 다시 만든 컴포넌트는 기본 자리로 공간 색인에 먼저 올랐다 — 되돌린 자리로 맞춰야 다음 프레임의 첫 질의(감각 · 이웃)가 기록과 같은 것을 고른다.
            liveManager.getSubsystem<SceneSpatialGridSubsystem>().refreshFrontBuffer();
            _step = RestoreStep::Derived;
            return true;
        }

        unique_ptr<ObjectRead> makeObjectRead( GameObjectManager& manager ) const
        {
            const GameObjectFormat format = _bSameProcess == SW_TRUE ? GameObjectFormat::RestoreIdentity : GameObjectFormat::WithIdentity;
            return make_unique<ObjectRead>( _purpose, _sceneBytes, format, manager );
        }

        [[nodiscard]] bool deserializeState( void* pInstance ) const
        {
            return BinarySerializer::deserialize( pInstance, *_pStateType, _stateBytes.data(), _stateBytes.size(), {}, SerializeContext::getDefault( _purpose ) ).isRead();
        }
    };

    GameStateSnapshot::GameStateSnapshot()
        : _listCapturedState{}
        , _pRestore{}
    {
    }

    GameStateSnapshot::~GameStateSnapshot() = default;

    bool GameStateSnapshot::beginCapture()
    {
        SW_PROFILE_SCOPE( "GT.StateCapture.components" );
        _listCapturedState.clear();
        const Scene* const       pScene   = game::ActiveSceneUtil::findActiveScene();
        GameObjectManager* const pManager = Scene::findObjectManager( pScene );
        if ( pManager == nullptr )
            return true;
        // 뜨는 워커가 물리 씬을 읽는다. 앞 틱이 워커에 넘긴 스텝이 돌고 있으면 먼저 기다린다.
        pManager->waitSubsystemJobs();
        // 코덱이 있는 형식인지는 형식마다 한 번만 묻는다.
        unordered_map<const TypeInfo*, uint8> mapHasCodec;
        const Scene::PartMembership&          partMembership = pScene->getPartMembership();
        pManager->forEachGameObject( GameFrameworkSceneIterationAccess::getKey(), [this, &mapHasCodec, &partMembership, pManager]( const GameObject* pObject )
        {
            bool bStateful = false;
            for ( const Component* pComponent : pObject->getComponents() )
            {
                const TypeInfo* const pType = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
                if ( pType == nullptr )
                    continue;
                // 코덱이 없어도 파생을 세운 주인이면 그 몸들의 상태를 싣는다(`ComponentStateCodec::captureObject`).
                bStateful           = bStateful || pManager->getSpawnedChildren().hasStateOf( pComponent->getHandle() );
                const auto inserted = mapHasCodec.try_emplace( pType, uint8{ SW_FALSE } );
                if ( inserted.second )
                {
                    const bool bHasCodec   = ComponentStateCodec::hasCodecFor( *pType );
                    inserted.first->second = bHasCodec ? SW_TRUE : SW_FALSE;
                    // 상태 함수가 있는데 코덱이 없으면 그 상태가 세이브 · 리플레이 키에서 조용히 빠진다(등록 줄을 빠뜨린 것).
                    if ( bHasCodec == false && pType->hasFlag( TypeDescFlag::OverridesSerializeState ) )
                    {
                        SW_LOG_ERROR_ID( "GameStateSnapshot.StateCodecMissing",
                                         "Component type '%#' has serializeState but no state codec is registered - its state is left out of saves and replay keys "
                                         "(register it with SW_COMPONENT_STATE_CODEC)",
                                         pType->_name.c_str() );
                    }
                }
                bStateful = bStateful || inserted.first->second == SW_TRUE;
            }
            if ( bStateful && GameStateSnapshotInternal::isInSceneSection( *pObject, partMembership ) )
                _listCapturedState.push_back( CapturedState{ pObject, pObject->getObjectID() } );
        } );
        // 읽는 것: 오브젝트마다 제 컴포넌트와 서비스의 const 조회. 쓰는 것: 제 칸 하나.
        // 코덱이 남의 월드 행렬을 읽을 때(놓은 외형 부품) 밀린 합성을 워커가 하지 않게 먼저 비운다.
        pManager->flushSceneTransforms();
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), span<CapturedState>( _listCapturedState ), ParallelSchedule::byCost(), []( uint32, CapturedState& state )
        { state._bCaptured = ComponentStateCodec::captureObject( *state._pObject, state._bytes ); } );
        // 못 뜬 오브젝트는 빈 상태 섹션으로 두지 않고 찍기 전체를 거절한다. 비운 채 이어 가면 그 컴포넌트가 빠진 봉투가 성공으로 나간다.
        const bool bEveryObjectCaptured = VectorUtil::allOf( _listCapturedState, []( const CapturedState& state )
        { return state._bCaptured; } );
        if ( bEveryObjectCaptured == false )
        {
            _listCapturedState.clear();
            return false;
        }
        // 순회 차례는 약속되지 않는다 — 찾기(`findCapturedState`)가 id 로 반 가르기를 한다. 실는 차례는 씬 섹션의 오브젝트 차례라 바이트는 그대로다.
        VectorUtil::sort( _listCapturedState, []( const CapturedState& lhs, const CapturedState& rhs )
        { return lhs._objectID < rhs._objectID; } );
        return true;
    }

    const GameStateSnapshot::CapturedState* GameStateSnapshot::findCapturedState( uint64 objectID ) const
    {
        return VectorUtil::findSortedBy<&CapturedState::_objectID>( _listCapturedState, objectID );
    }

    bool GameStateSnapshot::writeEnvelope( SerializePurpose purpose, const TypeInfo* pStateType, const void* pStateInstance, float64 playTime, const vector<uint8>& minigameBytes,
                                           vector<uint8>& outBytes, vector<ObjectWrite>* pInOutListObject )
    {
        Archive arch;
        GameStateSnapshotInternal::writeHeader( arch, GameStateSnapshotInternal::makeHeader( purpose, playTime, minigameBytes, vector<uint8>{} ) ); // 월드 이동 상태는 세이브(`wrapSaveEnvelope`)만 싣는다 — 같은 실행의 스냅숏은 흐름이 살아 있다
        if ( writeBody( purpose, pStateType, pStateInstance, pInOutListObject, arch ) == false )
            return false;
        outBytes = arch.releaseBytes(); // 봉투는 한 번 써서 그대로 넘긴다
        return true;
    }

    bool GameStateSnapshot::writeSaveBody( const TypeInfo* pStateType, const void* pStateInstance, SaveBody& outBody, vector<ObjectWrite>* pInOutListObject )
    {
        Archive arch;
        if ( writeBody( SerializePurpose::SaveGame, pStateType, pStateInstance, pInOutListObject, arch ) == false )
            return false;
        outBody._bytes = arch.releaseBytes();
        return true;
    }

    SaveEnvelope GameStateSnapshot::wrapSaveEnvelope( float64 playTime, const vector<uint8>& minigameBytes, const vector<uint8>& worldBytes, const SaveBody& body )
    {
        Archive arch;
        GameStateSnapshotInternal::writeHeader( arch, GameStateSnapshotInternal::makeHeader( SerializePurpose::SaveGame, playTime, minigameBytes, worldBytes ) );
        arch.writeBytes( body._bytes.data(), body._bytes.size() );
        SaveEnvelope envelope;
        envelope._bytes    = arch.releaseBytes();
        envelope._playTime = playTime;
        return envelope;
    }

    bool GameStateSnapshot::writeBody( SerializePurpose purpose, const TypeInfo* pStateType, const void* pStateInstance, vector<ObjectWrite>* pInOutListObject, Archive& arch )
    {
        vector<ObjectWrite>  listOwnObject; // 이어 쓰는 봉투가 없으면 여기서 쓰고 버린다
        vector<ObjectWrite>& listObject = pInOutListObject != nullptr ? *pInOutListObject : listOwnObject;
        // 1) 씬 오브젝트 바이너리 스냅샷
        //
        // 씬 없이 커스텀 상태만 찍는 것은 지원하는 사용법이라(GameFrameworkTest.GameInstanceSnapshotAndFileRoundTrip) 빈 섹션으로 잇고 Info 로 단서만 남긴다.
        // 오브젝트를 못 쓴 것은 세이브 실패다. 빈 씬 섹션으로 성공하면 불러올 때 씬이 통째로 비고, 상용 엔진도 부분 저장을 성공으로 치지 않는다.
        // 섹션 셋 모두 봉투 아카이브에 바로 쓴다(길이는 뒤에 채운다) — 섹션마다 따로 만든 버퍼를 다시 복사하지 않는다.
        const uint64    sceneLengthOffset = arch.beginSection();
        GameObjectWrite sceneWrite        = GameObjectWrite::NoScene;
        {
            // 찍기 구간(세이브만 재는 `GT.Save.capture`)을 나눠 잰다 — 이 아래 구간은 스냅숏 목적(되감기 · 미니게임 덮인 씬)도 함께 센다.
            SW_PROFILE_SCOPE( "GT.StateCapture.objects" );
            arch.appendWith( [this, purpose, &listObject, &sceneWrite]( vector<uint8>& bytes )
            { sceneWrite = serializeGameObjects( purpose, listObject, bytes ); } );
        }
        if ( sceneWrite == GameObjectWrite::ObjectFailed )
            return false;
        if ( sceneWrite == GameObjectWrite::NoScene )
            SW_LOG_INFO_ID( "GameStateSnapshot.GameObjectSnapshotEmpty", "The scene object snapshot is empty - there is no active scene or the game service is not bound. Only the custom state is saved." );
        const bool bHasSceneObjects = arch.getSize() > sceneLengthOffset + sizeof( uint32 );
        arch.endSection( sceneLengthOffset );

        // 2) 파생 클래스 커스텀 리플렉션 상태 스냅샷(상태가 없으면 빈 섹션)
        const uint64 stateLengthOffset = arch.beginSection();
        if ( pStateType != nullptr && pStateInstance != nullptr )
        {
            // 값 하나라도 싣지 못하면 세이브 전체를 실패로 돌려준다. 써 두면 로드에서 그 값이 빠진다. 이유는 직렬화기가 알린다.
            SW_PROFILE_SCOPE( "GT.StateCapture.reflected" );
            if ( BinarySerializer::serialize( pStateInstance, *pStateType, arch, {}, SerializeContext::getDefault( purpose ) ) == false )
                return false;
        }
        arch.endSection( stateLengthOffset );

        // 3) 씬 몫 — 살아 있는 오브젝트의 파일 id(다른 실행에서 새 id 를 받아도 셀 · 물리 상태가 파일 id 로 찾는다)와 스트리밍 셀 상태(셀에 든 오브젝트는 씬 섹션 대신 여기).
        const uint64 partLengthOffset = arch.beginSection();
        if ( bHasSceneObjects )
        {
            SW_PROFILE_SCOPE( "GT.StateCapture.scenePart" );
            if ( GameStateSnapshotInternal::write( GameFrameworkSceneIterationAccess::getKey(), purpose, game::ActiveSceneUtil::findActiveScene(), arch ) == false )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.ScenePartWriteFailed", "The scene part (file ids, streaming cells, data layers, sub-levels) could not be written - the snapshot is not made" );
                return false;
            }
        }
        arch.endSection( partLengthOffset );

        return arch.isOk(); // 섹션이 길이 한도를 넘으면 아카이브가 오류가 된다 — 잘린 봉투를 성공으로 내지 않는다
    }

    expected<GameStateSnapshot::SaveHeader, SnapshotRestoreFailure> GameStateSnapshot::readEnvelope( SerializePurpose purpose, const TypeInfo* pStateType, void* pStateInstance,
                                                                                                     const void* pInBuffer, uint32 size,
                                                                                                     unordered_map<uint64, uint64>* pOutMapObjectID )
    {
        RestoreProgress progress{ purpose, pStateType, pStateInstance };
        progress.open( pInBuffer, size );
        (void)progress.advance( FrameTimeBudget{} ); // 무제한 예산은 늘 한 번에 끝난다
        if ( progress._failure.has_value() )
            return unexpected<SnapshotRestoreFailure>{ *progress._failure };
        if ( pOutMapObjectID != nullptr )
            *pOutMapObjectID = std::move( progress._mapObjectID );
        return GameStateSnapshotInternal::makeSaveHeader( std::move( progress._header ) ); // 읽기 훅(`onAfterStateDeserialize`)은 부르는 쪽이 이 뒤에 부른다
    }

    void GameStateSnapshot::beginRestore( SerializePurpose purpose, const TypeInfo* pStateType, void* pStateInstance, const void* pInBuffer, uint32 size )
    {
        _pRestore = make_unique<RestoreProgress>( purpose, pStateType, pStateInstance );
        _pRestore->open( pInBuffer, size );
    }

    expected<bool, SnapshotRestoreFailure> GameStateSnapshot::advanceRestore( const FrameTimeBudget& budget )
    {
        SW_ASSERT( _pRestore != nullptr );
        if ( _pRestore->advance( budget ) == false )
            return false;
        const optional<SnapshotRestoreFailure> failure = _pRestore->_failure;
        _pRestore.reset();
        if ( failure.has_value() )
            return unexpected<SnapshotRestoreFailure>{ *failure };
        return true;
    }

    optional<SerializePurpose> GameStateSnapshot::findRestorePurpose() const
    {
        if ( _pRestore == nullptr || _pRestore->_sceneSerial != RestoreProgress::findActiveSceneSerial() )
            return nullopt;
        return _pRestore->_purpose;
    }

    void GameStateSnapshot::discardRestore()
    {
        _pRestore.reset();
    }

    bool GameStateSnapshot::upgradeEnvelope( vector<uint8>& inoutBytes )
    {
        constexpr const StateFormatDesc& kFormat = GameStateSnapshotInternal::kFormat;
        ByteReader                       reader{ inoutBytes.data(), inoutBytes.size() };
        const uint32                     tag            = reader.readUint32();
        const uint32                     version        = reader.readUint32();
        const bool                       bOlderEnvelope = tag == kFormat._tag && version < kFormat._version;
        if ( reader.hasFailed() || bOlderEnvelope == false )
            return true; // 잘린 봉투 · 다른 바이트 · 새 판은 읽기가 까닭을 남긴다
        return FormatUpgradeStep::upgradeWithHead( kFormat, version, inoutBytes );
    }

    optional<GameStateSnapshot::SaveHeader> GameStateSnapshot::readSaveHeader( const void* pInBuffer, uint32 size )
    {
        Archive                           arch( static_cast<const uint8*>( pInBuffer ), size );
        GameStateSnapshotInternal::Header header;
        if ( GameStateSnapshotInternal::readHeader( pInBuffer, size, arch, header ) == false )
            return nullopt;
        return GameStateSnapshotInternal::makeSaveHeader( std::move( header ) );
    }

    string GameStateSnapshot::findActiveSceneID()
    {
        const Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        return pScene != nullptr ? pScene->getSourcePath() : string{};
    }

    GameStateSnapshot::GameObjectWrite GameStateSnapshot::serializeGameObjects( SerializePurpose purpose, vector<ObjectWrite>& inoutListObject, vector<uint8>& outBytes ) const
    {
        const Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        if ( pScene == nullptr )
            return GameObjectWrite::NoScene;

        // 살아 있는 것만 담는다. `forEachGameObject` 가 파괴 대기 오브젝트를 이미 건너뛴다.
        if ( inoutListObject.empty() )
        {
            const Scene::PartMembership& partMembership = pScene->getPartMembership();
            pScene->getObjectManager()->forEachGameObject( GameFrameworkSceneIterationAccess::getKey(), [&inoutListObject, &partMembership]( const GameObject* pSavedObject )
            {
                if ( GameStateSnapshotInternal::isInSceneSection( *pSavedObject, partMembership ) )
                    inoutListObject.push_back( ObjectWrite{ pSavedObject } );
            } );
        }
        // 앞 봉투가 쓴 바이트가 이 목적에서도 같으면 그대로 잇는다. 미니게임 진입이 씬 전체를 두 번 직렬화하던 몫이다.
        vector<ObjectWrite*> listPending;
        for ( ObjectWrite& write : inoutListObject )
        {
            if ( write._bWritten == false || write._bPurposeDependent )
                listPending.push_back( &write );
        }

        // 오브젝트를 워커에 나눠 제 칸에 쓰고 순회 차례로 잇는다(바이트는 직렬과 같다).
        // 읽는 것: 제 컴포넌트와 부모 · 핸들 대상의 id. 쓰는 것: 제 칸과 제 씬 컴포넌트의 부착 필드(`syncAttachSerializeProperties` — 남은 읽지 않는다).
        TaskSubsystem::parallelFor( GameInstanceSubsystem::findSubsystem<TaskSubsystem>(), span<ObjectWrite*>( listPending ), ParallelSchedule::byCost(), [purpose]( uint32, ObjectWrite*& pPending )
        {
            SW_PROFILE_SCOPE( "Task.StateCapture.object" ); // 합을 `GT.StateCapture.objects` 로 나누면 실제로 몇 스레드가 돌았는지다
            ObjectWrite& write = *pPending;
            write._bytes.clear();
            write._bPurposeDependent = false;
            ObjectSaveParams params{ purpose };
            params._pOutPurposeDependent = &write._bPurposeDependent;
            ObjectStateSerializer::writeIdentity( ObjectStateSerializer::captureIdentity( write._pObject ), write._bytes );
            write._bWritten = ObjectStateSerializer::save( write._pObject, write._bytes, params );
        } );

        SW_PROFILE_SCOPE( "GT.StateCapture.objects.append" );
        // 이어 붙일 크기를 안다 — 한 번에 잡아 봉투가 자라며 앞 내용을 다시 옮기지 않게 한다(오브젝트마다 길이 칸 하나, 상태는 뜬 것 모두).
        size_t appendBytes = sizeof( uint32 );
        for ( const ObjectWrite& write : inoutListObject )
        {
            appendBytes += write._bytes.size() + sizeof( uint32 );
        }
        for ( const CapturedState& state : _listCapturedState )
        {
            appendBytes += state._bytes.size();
        }
        outBytes.reserve( outBytes.size() + appendBytes );

        // 게임오브젝트 개수를 맨 앞에 쓴다.
        ByteWriter writer{ outBytes };
        writer.writeUint32( static_cast<uint32>( inoutListObject.size() ) );
        for ( const ObjectWrite& write : inoutListObject )
        {
            // 개수를 이미 앞에 적었으므로 하나라도 못 쓰면 개수와 본문이 어긋난다. 그래서 통째로 실패로 처리한다.
            if ( write._bWritten == false )
            {
                SW_LOG_ERROR_ID( "GameStateSnapshot.GameObjectCouldNot", "Scene object '%#' could not be serialized - the snapshot is not taken", write._pObject->getName().c_str() );
                return GameObjectWrite::ObjectFailed;
            }
            writer.writeBytes( write._bytes.data(), write._bytes.size() );
            // PROPERTY 밖 상태는 `beginCapture` 가 떠 둔 것이다.
            const CapturedState* const pState = findCapturedState( write._pObject->getObjectID() );
            if ( pState != nullptr )
                writer.writeByteVector( pState->_bytes );
            else
                writer.writeUint32( 0 ); // 빈 상태 섹션(길이 0)
        }

        return GameObjectWrite::Written;
    }
} // namespace sw
