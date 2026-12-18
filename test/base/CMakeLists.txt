add_executable(CruBaseTest
	BaseTest.cpp
	DictionaryTest.cpp
	EventTest.cpp
	FunctionTest.cpp
	GuardTest.cpp
	JsonTest.cpp
	PropertyTreeTest.cpp
	SelfResolvableTest.cpp
	StringUtilTest.cpp
	SubProcessTest.cpp
	TimerTest.cpp
	TomlTest.cpp
	concurrent/RcuTest.cpp
	concurrent/StopTokenTest.cpp
	concurrent/ThreadPoolTest.cpp
	concurrent/ThreadTest.cpp
	datamodel/DataTypeTest.cpp
	datamodel/DataValidatorTest.cpp
	io/AutoReadStreamTest.cpp
	io/BufferStreamTest.cpp
	io/MemoryStreamTest.cpp
	xml/ParserTest.cpp
)
target_link_libraries(CruBaseTest PRIVATE CruBase CruTestBase)

add_executable(CruTestHelperEcho
	SubProcessHelper/CruEcho.cpp
)

add_executable(CruTestHelperTee
	SubProcessHelper/CruTee.cpp
)

add_dependencies(CruBaseTest CruTestHelperEcho CruTestHelperTee)

target_compile_definitions(CruBaseTest PRIVATE
	CRU_TEST_HELPER_ECHO_LOCATION="$<TARGET_FILE:CruTestHelperEcho>"
	CRU_TEST_HELPER_TEE_LOCATION="$<TARGET_FILE:CruTestHelperTee>"
)

if (UNIX AND NOT EMSCRIPTEN)
	target_sources(CruBaseTest PRIVATE
		platform/unix/EventLoopTest.cpp
		platform/unix/UnixFileTest.cpp
		platform/unix/UnixFileStreamTest.cpp
	)
endif()

if (WIN32)
	target_sources(CruBaseTest PRIVATE
		platform/win/StreamTest.cpp
	)
endif()

cru_catch_discover_tests(CruBaseTest)
