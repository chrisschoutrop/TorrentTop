#include "TuiApp.hpp"

#include <cstdint>

#define BOOST_TEST_MODULE test_TuiApp
#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(test_progress_fraction_zero_total)
{
	UiState state;
	state.total_size = 0;
	state.bytes_verified = 100;
	BOOST_CHECK_EQUAL(TuiApp::progress_fraction(state), 0.0);
}

BOOST_AUTO_TEST_CASE(test_progress_fraction_complete)
{
	UiState state;
	state.total_size = 1000;
	state.bytes_verified = 1000;
	BOOST_CHECK_EQUAL(TuiApp::progress_fraction(state), 1.0);
}

BOOST_AUTO_TEST_CASE(test_progress_fraction_clamped_over)
{
	UiState state;
	state.total_size = 1000;
	state.bytes_verified = 1500;
	BOOST_CHECK_EQUAL(TuiApp::progress_fraction(state), 1.0);
}

BOOST_AUTO_TEST_CASE(test_progress_fraction_half)
{
	UiState state;
	state.total_size = 1000;
	state.bytes_verified = 500;
	BOOST_CHECK_EQUAL(TuiApp::progress_fraction(state), 0.5);
}

BOOST_AUTO_TEST_CASE(test_state_color_mapping)
{
	BOOST_CHECK(TuiApp::state_color("complete") == ftxui::Color::Green);
	BOOST_CHECK(TuiApp::state_color("error") == ftxui::Color::Red);
	BOOST_CHECK(TuiApp::state_color("downloading") == ftxui::Color::Yellow);
	BOOST_CHECK(TuiApp::state_color("announcing") == ftxui::Color::Yellow);
	BOOST_CHECK(TuiApp::state_color("idle") == ftxui::Color::White);
	BOOST_CHECK(TuiApp::state_color("stopped") == ftxui::Color::White);
}
