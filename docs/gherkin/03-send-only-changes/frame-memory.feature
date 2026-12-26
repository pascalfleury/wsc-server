# Sources: DATAPATH.org, D-07, D-26; src/memory/frame_pool.cc, frame_pool.h
Feature: Memory for received packets
  Received packets live in pooled frames that are reused, so that steady
  traffic allocates nothing.

  @N-01 @D-26
  Scenario: Steady traffic allocates nothing
    Given traffic whose packets keep the same sizes
    When the pool has a frame for each packet in use
    Then further packets reuse free frames and no memory is allocated

  @D-26
  Scenario: The newest free frame that fits is taken
    Given several free frames that are large enough
    When a packet arrives
    Then the frame that was used last is taken
    And frames that are not needed grow old and are freed

  @D-26
  Scenario: A frame that is far too large is not used
    Given a free frame that is more than 1024 bytes larger than the packet and was used in the last 10 seconds
    When the packet arrives
    Then a new frame of the packet's size is made

  @D-26
  Scenario: An old frame that is too large is used one last time
    Given a free frame that is more than 1024 bytes too large and was not used for more than 10 seconds
    When a packet arrives
    Then the packet gets that frame
    And the frame leaves the pool and is freed after this use

  @D-26
  Scenario: Idle frames are freed
    Given a free frame that was not used for more than 10 seconds
    When the sweep runs, once a second
    Then the frame is freed

  @D-26
  Scenario: A frame in use is never freed or reused
    Given an output still holds a frame
    Then neither the sweep nor a new packet touches it

  @D-26
  Scenario: The pool has a limit
    Given the frames of the pool have 64 MiB together
    When a packet needs a new frame
    Then free frames are dropped, the one unused for longest first, until it fits
    But if that is not enough, the packet is refused and "/frame_pool/exhausted" counts it

  @D-26 @doc_differs
  Scenario: The values of the pool are fixed
    # DATAPATH.org names max_slot_waste, slot_idle_timeout and max_pool_bytes.
    Then no setting changes the 1024 bytes, the 10 seconds or the 64 MiB
