/**
 * @file HubIslandShareComponent.h
 * @brief 만든 섬의 온라인 공유 창구입니다. 복셀 플레이어 폰에 붙어, 누른 버튼을 사용자 제작 콘텐츠 키트(`UserContentClient`)의 요청으로 바꾸고 받은 섬을 복셀 디렉터에 넘깁니다.
 * @details 올리기 · 목록 · 받기 · 신고 · 내리기는 서버가 판정한다(로그인 · 종류 · 크기 · 계정 상한 · 속도 제한 · 소유). 여기는 요청만 내고 답을 알림과 감시 값으로 보인다.
 *          받은 바이트는 남이 만든 것이라 믿지 않는다. 디렉터의 읽기(`VoxelGameModeComponent::applyIslandBytes`)가 검사하고 이 지도와 맞지 않으면 버린다.
 *          포트나이트 크리에이티브의 섬 코드 · 마리오 메이커의 코스 올리기 자리다. 목록에서 고르는 화면은 아직 없어 버튼으로 다음 섬을 고른다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class HubIslandShareReplyState;
    class VoxelGameModeComponent;

    /**
     * @class HubIslandShareComponent
     * @brief 폰 버튼 다섯(올리기 · 다음 섬 고르기 · 받기 · 신고 · 내리기)을 온라인 요청으로 바꿉니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Hub Island Share", Tooltip = "Shares the voxel island online: upload, browse, fetch, report and remove" )
    class HubIslandShareComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HubIslandShareComponent( GameObject& owner );
        ~HubIslandShareComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        FUNCTION( Watch = "Hub.IslandShareUploads", Tooltip = "Islands of this player the server accepted" )
        int32 getUploadCount() const;
        FUNCTION( Watch = "Hub.IslandShareListed", Tooltip = "Shared islands in the last list reply" )
        int32 getListedCount() const;
        FUNCTION( Watch = "Hub.IslandShareReports", Tooltip = "Reports of this player the server accepted" )
        int32 getReportCount() const;
        FUNCTION( Watch = "Hub.IslandShareRemoves", Tooltip = "Own shared islands the server removed" )
        int32 getRemoveCount() const;
        /** @brief 마지막 공유 요청의 결과 이름입니다(`Ok` · 업무 결과 · 공통 오류). 비면 아직 답이 없습니다. */
        FUNCTION( Watch = "Hub.IslandShareLastReply", Tooltip = "Outcome name of the last island share request" )
        string getLastReply() const;

    private:
        /** @brief 버튼 하나가 하는 일입니다. */
        enum class Command : uint8
        {
            None = 0,
            Share,  ///< 지금 섬을 올린다
            Browse, ///< 목록을 다시 받고 다음 섬을 고른다
            Fetch,  ///< 고른 섬을 받아 월드에 적용한다(지금 섬을 덮으므로 두 번 눌러야 보낸다)
            Report, ///< 고른 섬을 신고한다
            Remove  ///< 고른 섬이 내 것이면 내린다
        };

        /** @brief 틱 뒤(게임 스레드)에 받은 섬을 디렉터에 넘기고, 누른 버튼(`_pendingCommand`)의 요청을 내고, 쌓인 알림을 띄웁니다. */
        void runPending( GameObjectManager& manager );
        /** @brief `_gameMode` 의 복셀 디렉터입니다. 없으면(씬 설정 잘못) 오류 로그와 알림을 남기고 nullptr 입니다. */
        VoxelGameModeComponent* findDirector( GameObjectManager& manager ) const;
        /** @brief @p command 의 요청을 냅니다. 세션 · 고른 섬이 없으면 까닭을 알림에 남깁니다. */
        void sendRequest( Command command, const VoxelGameModeComponent& director );

    private:
        PROPERTY( Category = "Scene", DisplayName = "Game Mode", Tooltip = "Object with the VoxelGameModeComponent whose island is shared" )
        GameObjectHandle _gameMode{};
        PROPERTY( Required, Category = "Share", DisplayName = "Content Kind", Tooltip = "User content kind of the island on the online server; the userContent kit settings of the server list it" )
        string _contentKind{};
        PROPERTY( Category = "Input", DisplayName = "Share Button", Tooltip = "Pawn button that uploads the island (empty: none)" )
        hashed_string _shareButton{};
        PROPERTY( Category = "Input", DisplayName = "Browse Button", Tooltip = "Pawn button that lists shared islands and selects the next one (empty: none)" )
        hashed_string _browseButton{};
        PROPERTY( Category = "Input", DisplayName = "Fetch Button", Tooltip = "Pawn button that downloads the selected island into the world (empty: none)" )
        hashed_string _fetchButton{};
        PROPERTY( Category = "Input", DisplayName = "Report Button", Tooltip = "Pawn button that reports the selected island (empty: none)" )
        hashed_string _reportButton{};
        PROPERTY( Category = "Input", DisplayName = "Remove Button", Tooltip = "Pawn button that removes the selected island when it is this player's (empty: none)" )
        hashed_string _removeButton{};
        PROPERTY( Category = "Share", DisplayName = "Fetch Confirm Window", Units = s, Min = 0.1, Tooltip = "Fetching replaces the current island; the second press within this time sends the request" )
        Duration _fetchConfirmWindow{ Duration::fromSeconds( 5 ) };
        PROPERTY( Transient )
        shared_ptr<HubIslandShareReplyState> _replyState; ///< 요청 답이 약한 참조로 잡는다(컴포넌트가 먼저 사라지면 답을 버린다)
        PROPERTY( Transient )
        optional<int32> _shareIndex;
        PROPERTY( Transient )
        optional<int32> _browseIndex;
        PROPERTY( Transient )
        optional<int32> _fetchIndex;
        PROPERTY( Transient )
        optional<int32> _reportIndex;
        PROPERTY( Transient )
        optional<int32> _removeIndex;
        PROPERTY( Transient )
        string _fetchConfirmKey{}; ///< 받기를 한 번 누른 섬의 키
        PROPERTY( Transient )
        Countdown _fetchConfirm{}; ///< 받기를 한 번 더 누를 수 있는 남은 시간
        PROPERTY( Transient )
        uint8 _pendingCommand{ 0 }; ///< 이번 틱에 누른 버튼(`Command`). 틱 뒤에 꺼낸다
        PROPERTY( Transient, ReadOnly, Watch = "Hub.IslandShareFetches", Tooltip = "Shared islands received and handed to the voxel world" )
        int32 _fetchCount{ 0 };
    };
} // namespace sw
