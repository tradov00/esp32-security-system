#include <Arduino.h>
#include <unity.h>

#include "SecurityLogic.h"

SecurityLogic logic;

// ============================================================
// TEST SETUP
// ============================================================

void setUp() {
    logic = SecurityLogic();
}

void tearDown() {
}

// ============================================================
// FSM TESTS
// ============================================================

void test_initial_state_is_disarmed() {
    TEST_ASSERT_EQUAL(
        DISARMED,
        logic.getState()
    );
}

void test_disarmed_to_armed() {
    TEST_ASSERT_TRUE(
        logic.transitionTo(ARMED)
    );

    TEST_ASSERT_EQUAL(
        ARMED,
        logic.getState()
    );
}

void test_disarmed_cannot_transition_directly_to_alarm() {
    TEST_ASSERT_FALSE(
        logic.transitionTo(ALARM_TRIGGERED)
    );

    TEST_ASSERT_EQUAL(
        DISARMED,
        logic.getState()
    );
}

void test_armed_to_alarm() {
    logic.transitionTo(ARMED);

    TEST_ASSERT_TRUE(
        logic.transitionTo(ALARM_TRIGGERED)
    );

    TEST_ASSERT_EQUAL(
        ALARM_TRIGGERED,
        logic.getState()
    );
}

void test_armed_to_disarmed() {
    logic.transitionTo(ARMED);

    TEST_ASSERT_TRUE(
        logic.transitionTo(DISARMED)
    );

    TEST_ASSERT_EQUAL(
        DISARMED,
        logic.getState()
    );
}

void test_alarm_to_armed() {
    logic.transitionTo(ARMED);
    logic.transitionTo(ALARM_TRIGGERED);

    TEST_ASSERT_TRUE(
        logic.transitionTo(ARMED)
    );

    TEST_ASSERT_EQUAL(
        ARMED,
        logic.getState()
    );
}

void test_alarm_to_disarmed() {
    logic.transitionTo(ARMED);
    logic.transitionTo(ALARM_TRIGGERED);

    TEST_ASSERT_TRUE(
        logic.transitionTo(DISARMED)
    );

    TEST_ASSERT_EQUAL(
        DISARMED,
        logic.getState()
    );
}

void test_same_state_transition_is_rejected() {
    TEST_ASSERT_FALSE(
        logic.transitionTo(DISARMED)
    );
}

// ============================================================
// PIN FORMAT TESTS
// ============================================================

void test_valid_pin_format() {
    TEST_ASSERT_TRUE(
        logic.isValidPINFormat("1234")
    );
}

void test_pin_with_less_than_four_digits_is_invalid() {
    TEST_ASSERT_FALSE(
        logic.isValidPINFormat("123")
    );
}

void test_pin_with_more_than_four_digits_is_invalid() {
    TEST_ASSERT_FALSE(
        logic.isValidPINFormat("12345")
    );
}

void test_pin_with_letters_is_invalid() {
    TEST_ASSERT_FALSE(
        logic.isValidPINFormat("12A4")
    );
}

void test_null_pin_is_invalid() {
    TEST_ASSERT_FALSE(
        logic.isValidPINFormat(nullptr)
    );
}

// ============================================================
// AUTHENTICATION TESTS
// ============================================================

void test_correct_pin_is_accepted() {
    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 1000) == PINResult::ACCEPTED
    );
}

void test_incorrect_pin_is_rejected() {
    TEST_ASSERT_TRUE(
        logic.authenticatePIN("9999", 1000) == PINResult::INCORRECT
    );

    TEST_ASSERT_EQUAL(
        1,
        logic.getFailedAttempts()
    );
}

void test_invalid_pin_format_does_not_count_as_failed_attempt() {
    TEST_ASSERT_TRUE(
        logic.authenticatePIN("12A4", 1000) == PINResult::INVALID_FORMAT
    );

    TEST_ASSERT_EQUAL(
        0,
        logic.getFailedAttempts()
    );
}

void test_correct_pin_resets_failed_attempts() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);

    TEST_ASSERT_EQUAL(
        2,
        logic.getFailedAttempts()
    );

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 3000) == PINResult::ACCEPTED
    );

    TEST_ASSERT_EQUAL(
        0,
        logic.getFailedAttempts()
    );
}

// ============================================================
// LOCKOUT TESTS
// ============================================================

void test_three_failed_attempts_activate_lockout() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);
    logic.authenticatePIN("9999", 3000);

    TEST_ASSERT_TRUE(
        logic.isLockoutActive(3000)
    );
}

void test_authentication_is_blocked_during_lockout() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);
    logic.authenticatePIN("9999", 3000);

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 4000) == PINResult::LOCKED
    );
}

void test_lockout_expires_after_thirty_seconds() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);
    logic.authenticatePIN("9999", 3000);

    TEST_ASSERT_TRUE(
        logic.isLockoutActive(32999)
    );

    TEST_ASSERT_FALSE(
        logic.isLockoutActive(33000)
    );
}

void test_authentication_works_after_lockout_expires() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);
    logic.authenticatePIN("9999", 3000);

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 33000) == PINResult::ACCEPTED
    );
}

void test_lockout_remaining_time() {
    logic.authenticatePIN("9999", 1000);
    logic.authenticatePIN("9999", 2000);
    logic.authenticatePIN("9999", 3000);

    TEST_ASSERT_EQUAL(
        30,
        logic.getLockoutRemainingSeconds(3000)
    );

    TEST_ASSERT_EQUAL(
        20,
        logic.getLockoutRemainingSeconds(13000)
    );
}

// ============================================================
// PIN CHANGE TESTS
// ============================================================

void test_new_pin_can_be_set() {
    TEST_ASSERT_TRUE(
        logic.setPIN("5678")
    );

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("5678", 1000) == PINResult::ACCEPTED
    );
}

void test_old_pin_is_rejected_after_pin_change() {
    TEST_ASSERT_TRUE(
        logic.setPIN("5678")
    );

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 1000) == PINResult::INCORRECT
    );
}

void test_invalid_new_pin_is_rejected() {
    TEST_ASSERT_FALSE(
        logic.setPIN("12AB")
    );

    TEST_ASSERT_TRUE(
        logic.authenticatePIN("1234", 1000) == PINResult::ACCEPTED
    );
}

// ============================================================
// TEST RUNNER
// ============================================================

void setup() {
    delay(1000);

    UNITY_BEGIN();

    // FSM tests
    RUN_TEST(test_initial_state_is_disarmed);
    RUN_TEST(test_disarmed_to_armed);
    RUN_TEST(test_disarmed_cannot_transition_directly_to_alarm);
    RUN_TEST(test_armed_to_alarm);
    RUN_TEST(test_armed_to_disarmed);
    RUN_TEST(test_alarm_to_armed);
    RUN_TEST(test_alarm_to_disarmed);
    RUN_TEST(test_same_state_transition_is_rejected);

    // PIN format tests
    RUN_TEST(test_valid_pin_format);
    RUN_TEST(test_pin_with_less_than_four_digits_is_invalid);
    RUN_TEST(test_pin_with_more_than_four_digits_is_invalid);
    RUN_TEST(test_pin_with_letters_is_invalid);
    RUN_TEST(test_null_pin_is_invalid);

    // Authentication tests
    RUN_TEST(test_correct_pin_is_accepted);
    RUN_TEST(test_incorrect_pin_is_rejected);
    RUN_TEST(test_invalid_pin_format_does_not_count_as_failed_attempt);
    RUN_TEST(test_correct_pin_resets_failed_attempts);

    // Lockout tests
    RUN_TEST(test_three_failed_attempts_activate_lockout);
    RUN_TEST(test_authentication_is_blocked_during_lockout);
    RUN_TEST(test_lockout_expires_after_thirty_seconds);
    RUN_TEST(test_authentication_works_after_lockout_expires);
    RUN_TEST(test_lockout_remaining_time);

    // PIN change tests
    RUN_TEST(test_new_pin_can_be_set);
    RUN_TEST(test_old_pin_is_rejected_after_pin_change);
    RUN_TEST(test_invalid_new_pin_is_rejected);

    UNITY_END();
}

void loop() {
}
