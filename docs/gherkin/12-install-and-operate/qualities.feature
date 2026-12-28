# Sources: FUNCTIONAL.org "Non-functional" N-01..N-06, F-80, CODING.org,
# PLATFORM.org "CI", D-02, D-25, D-30, D-32; .github/workflows/ci.yml
@checked_elsewhere
Feature: Qualities of the program
  Rules for the program as a whole. Tools check them, not a client.

  @N-01
  Scenario: Memory
    Given traffic whose sizes do not change
    Then the path of a packet takes no memory from the heap

  @N-02
  Scenario: Fan-out
    Then several outputs share the bytes of a packet

  @N-03
  Scenario: Speed
    Then many universes run at 44 frames a second, checked by "wsc-load" in the tests

  @N-04 @D-02
  Scenario: No exceptions
    Then the project's code is built without C++ exceptions, except for the wrapper of the MIDI library

  @N-05
  Scenario: Language
    Then the code is C++23

  @N-06 @D-25
  Scenario: Style and tests
    Then CI checks the format, clang-tidy, the sanitizers and the smallest allowed test coverage

  @D-30
  Scenario: Input from the network
    Then everything that decodes bytes from the network or a device is fuzzed

  @D-32
  Scenario: Modules
    Then the modules depend on each other in one direction only

  @F-80
  Scenario Outline: Systems
    Then CI builds and tests the server on <system>

    Examples:
      | system             |
      | Linux on x86-64    |
      | Linux on arm64     |
      | macOS              |
      | Windows            |
