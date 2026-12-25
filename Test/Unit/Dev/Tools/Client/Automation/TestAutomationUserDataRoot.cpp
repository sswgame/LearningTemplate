#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/File/FileUtil.h"
#include "Core/File/UserDataPath.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationUserDataRoot.h"
#include "Dev/Tools/DevToolsVariables.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationUserDataRoot )

// AutomationUserDataRootTest — 시나리오 실행의 사용자 데이터 뿌리가 자동화 폴더(`Automation`) 밖이면 세션 시작이 거절되는 규칙(`validateUnderBase` · `resolve`)과
// 사람의 폴더가 바뀌었는지 보는 도장(`UserDataFolderStat`)(nogpu).

namespace
{
    /** @brief 시험 동안 `SW_USER_DATA_ROOT` 를 바꾸고 끝에 되돌립니다. */
    class ScopedUserDataRoot
    {
    public:
        ScopedUserDataRoot()
            : _bHadValue{ static_cast<uint8>( sw::Process::tryReadEnvironment( sw::kUserDataRootVariable, _previous ) ? SW_TRUE : SW_FALSE ) }
        {
        }
        ~ScopedUserDataRoot()
        {
            if ( _bHadValue )
                (void)sw::Process::trySetEnvironment( sw::kUserDataRootVariable, _previous ); // 소멸자에서는 알릴 길이 없다 — 읽은 이름이라 유효하다
            else
                (void)sw::Process::tryUnsetEnvironment( sw::kUserDataRootVariable ); // 위와 같다
        }
        ScopedUserDataRoot( const ScopedUserDataRoot& )            = delete;
        ScopedUserDataRoot& operator=( const ScopedUserDataRoot& ) = delete;

    private:
        sw::string _previous;
        uint8      _bHadValue : 1;
    };
} // namespace

/**
 * @brief [AutomationUserDataRootTest] 자동화 폴더 아래만 통과하고, 그 폴더 자신 · 이름이 겹치는 옆 폴더 · `..` 로 벗어나는 경로 · 상대 경로는 거절한다
 * @details 변이: 앞머리 비교에 `/` 를 빼면 `Automation2/x` 가, `..` 검사를 빼면 `Automation/../x` 가 통과해 이 시험이 진다.
 */
SW_TEST_CASE( AutomationUserDataRootTest, OnlyRootsUnderTheAutomationFolderPass )
{
    const sw::string base = sw::AutomationUserDataRoot::getBaseFolder().str();
    // 판정할 뿌리를 `<base><꼬리>` 로 만든다 — 경로라 잘리지 않게 StringBuilder 를 쓴다.
    sw::StringBuilder<sw::constant::buffer::kMax1024> root;
    for ( const sw::string_view tail : { "/Runs/12-34/userdata", "/Runs/12-34/dx12/userdata", "/UserData/sequence.hub.velmora_carry/" } )
    {
        root.clear();
        root.appendFormat( "%#%#", base, tail );
        SW_EXPECT_TRUE( sw::AutomationUserDataRoot::validateUnderBase( root.view(), base ).has_value() );
    }

    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateUnderBase( base, base ).has_value() );
    for ( const sw::string_view tail : { "2/Runs/12-34", "/../../../escaped" } )
    {
        root.clear();
        root.appendFormat( "%#%#", base, tail );
        SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateUnderBase( root.view(), base ).has_value() );
    }
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateUnderBase( "Automation/Runs/12-34/userdata", base ).has_value() );
    root.clear();
    root.appendFormat( "%#/Other", sw::PathText::getFolderPart( base ) );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateUnderBase( root.view(), base ).has_value() );
}

/**
 * @brief [AutomationUserDataRootTest] 대소문자만 다른 폴더는 OS 규칙을 따른다 — Windows 는 같은 폴더라 통과, 리눅스는 다른(바깥) 폴더라 거절
 * @details 변이: 비교를 소문자로 접으면(예전 `normalizePath`) 리눅스에서 `.../automation/Runs/12-34` 가 통과해 이 시험이 진다.
 */
SW_TEST_CASE( AutomationUserDataRootTest, CaseOnlyDifferenceFollowsTheOSRule )
{
    const sw::string                                  base = sw::AutomationUserDataRoot::getBaseFolder().str(); // `.../Automation`
    sw::StringBuilder<sw::constant::buffer::kMax1024> otherCasedBuilder;
    otherCasedBuilder.appendFormat( "%#/automation/Runs/12-34", sw::PathText::getFolderPart( base ) );
    const sw::string_view otherCased = otherCasedBuilder.view();
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_TRUE( sw::AutomationUserDataRoot::validateUnderBase( otherCased, base ).has_value() );
#elif defined( SW_PLATFORM_POSIX )
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateUnderBase( otherCased, base ).has_value() );
#else
    #error "Unsupported platform"
#endif
}

/**
 * @brief [AutomationUserDataRootTest] 상태 자리 변수가 사람의 폴더 자신이거나 그 아래면 거절하고, 자동화 폴더 · 이름만 겹치는 옆 폴더는 받는다. 백엔드별 부모는 상태 자리 인자를 찾아낸다
 * @details 변이: 폴더 자신 판정을 빼면 `State/Editor` 그대로가, 인자 이름 비교를 앞머리로 하면 이름 뒤에 글자가 더 붙은 인자가 걸려 이 시험이 진다.
 */
SW_TEST_CASE( AutomationUserDataRootTest, StatePathsMayNotPointAtThePersonFolders )
{
    const sw::string                                  base = sw::AutomationUserDataRoot::getBaseFolder().str();
    sw::StringBuilder<sw::constant::buffer::kMax1024> path;
    path.appendFormat( "%#/PersonEditor", sw::PathText::getFolderPart( base ) );
    const sw::string             person( path.view() );
    const sw::vector<sw::string> listPerson{ person };
    using sw::gv_editorStateDir;
    using sw::gv_userSettingsFile;
    const sw::string_view editorStateDir   = SW_GLOBAL_VARIABLE_NAME( gv_editorStateDir );
    const sw::string_view userSettingsFile = SW_GLOBAL_VARIABLE_NAME( gv_userSettingsFile );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateStatePath( editorStateDir, person, listPerson ).has_value() );
    path.clear();
    path.appendFormat( "%#/usersettings.json", person );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::validateStatePath( userSettingsFile, path.view(), listPerson ).has_value() );
    path.clear();
    path.appendFormat( "%#2", person );
    SW_EXPECT_TRUE( sw::AutomationUserDataRoot::validateStatePath( editorStateDir, path.view(), listPerson ).has_value() );
    path.clear();
    path.appendFormat( "%#/statedir.layout", base );
    SW_EXPECT_TRUE( sw::AutomationUserDataRoot::validateStatePath( editorStateDir, path.view(), listPerson ).has_value() );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::makePersonFolders().empty() ); // 적어도 `State/Editor`

    sw::vector<sw::string> listShared{ "-unattended" };
    sw::StringBuilder<>::emplaceFormatTo( listShared, "-%#=C:/x", editorStateDir );
    listShared.push_back( "-gv_firstScene=a" );
    const sw::optional<sw::string> shared = sw::AutomationUserDataRoot::findSharedStateArgument( listShared );
    SW_EXPECT_TRUE( shared.has_value() && *shared == listShared[1] );

    sw::vector<sw::string> listLongerName{ "-unattended" };
    sw::StringBuilder<>::emplaceFormatTo( listLongerName, "-%#X=C:/x", editorStateDir );
    sw::StringBuilder<>::emplaceFormatTo( listLongerName, "-%#Name", userSettingsFile );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::findSharedStateArgument( listLongerName ).has_value() );

    sw::vector<sw::string> listSettings;
    sw::StringBuilder<>::emplaceFormatTo( listSettings, "-%#=a.json", userSettingsFile );
    SW_EXPECT_TRUE( sw::AutomationUserDataRoot::findSharedStateArgument( listSettings ).has_value() );
}

/**
 * @brief [AutomationUserDataRootTest] 세션 시작 판정 — 환경 변수가 자동화 폴더 밖(사람의 OS 폴더)이면 거절하고, 명시 허락이 있을 때만 받는다. 안이면 그대로 쓴다
 * @details `AutomationUserDataSubsystem` 이 이 판정으로 기동을 멈춘다(종료 11). 변이: 밖 뿌리를 받아 주면 첫 단언이 진다.
 */
SW_TEST_CASE( AutomationUserDataRootTest, SessionRejectsRootOutsideTheAutomationFolder )
{
    ScopedUserDataRoot                                restore;
    const sw::string                                  platformFolder = sw::UserDataPath::findPlatformDataFolder( "" ).str();
    sw::StringBuilder<sw::constant::buffer::kMax1024> path;
    if ( platformFolder.empty() )
        path.appendFormat( "%#/Other", sw::PathText::getFolderPart( sw::AutomationUserDataRoot::getBaseFolder().str() ) );
    else
        path.append( sw::string_view{ platformFolder } );
    const sw::string outside( path.view() );

    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( sw::kUserDataRootVariable, outside ) );
    SW_EXPECT_FALSE( sw::AutomationUserDataRoot::resolve( false ).has_value() );
    const sw::expected<sw::string> allowed = sw::AutomationUserDataRoot::resolve( true );
    SW_EXPECT_TRUE( allowed.has_value() && *allowed == outside );

    path.clear();
    path.appendFormat( "%#/unit_test_root", sw::AutomationUserDataRoot::getBaseFolder().str() );
    const sw::string inside( path.view() );
    SW_REQUIRE_TRUE( sw::Process::trySetEnvironment( sw::kUserDataRootVariable, inside ) );
    const sw::expected<sw::string> accepted = sw::AutomationUserDataRoot::resolve( false );
    SW_EXPECT_TRUE( accepted.has_value() && *accepted == inside );
    path.clear();
    path.appendFormat( "%#/userdata", inside );
    SW_EXPECT_TRUE( sw::AutomationUserDataRoot::makeRunUserDataRoot( sw::FileUtil::toDiskPath( inside ) ).str() == sw::string( path.view() ) );
}

/**
 * @brief [AutomationUserDataRootTest] 도장은 파일을 더하면 달라지고 그대로면 같다. 없는 폴더는 있는 폴더와 다르다
 */
SW_TEST_CASE( AutomationUserDataRootTest, FolderStampChangesWhenAFileIsAdded )
{
    const sw::AbsolutePath folder = sw::AutomationUserDataRoot::getBaseFolder().join( "unit_test_stamp" );
    (void)sw::FileUtil::removeFolder( folder );
    const sw::UserDataFolderStat missing = sw::UserDataFolderStat::take( folder );
    SW_EXPECT_FALSE( missing._bExists );

    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( folder ).has_value() );
    const sw::UserDataFolderStat empty = sw::UserDataFolderStat::take( folder );
    SW_EXPECT_TRUE( empty != missing );
    SW_EXPECT_TRUE( sw::UserDataFolderStat::take( folder ) == empty );

    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( folder.join( "save.dat" ), "x" ).has_value() );
    SW_EXPECT_TRUE( sw::UserDataFolderStat::take( folder ) != empty );
    (void)sw::FileUtil::removeFolder( folder );
}

SW_TEST_FILE_END()
