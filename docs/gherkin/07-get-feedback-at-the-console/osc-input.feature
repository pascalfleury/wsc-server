# Sources: FUNCTIONAL.org F-40, F-41, ADAPTERS.org "OscToWsc", CONFIG.org;
# src/translators/osc/*, src/osc/osc.cc
Feature: OSC input as feedback
  OSC messages from devices go to the consoles as feedback. Who gets it, and
  how often, is in "Feedback reaches the consoles".

  Rule: Receiving

    @F-40
    Scenario: Off until a port is configured
      Given client A is connected
      When a device sends the OSC message /mixer/3/fader with float32 0.5 to port 9001
      Then client A gets no feedback
      And the log does not say "OSC input on UDP port"

    @F-40
    Scenario: Messages in a bundle
      Each message becomes one feedback message. The time of the bundle is
      ignored.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends to port 9001 an OSC bundle with
        | message               |
        | /mixer/1/fader        |
        | /mixer/2/fader        |
        | /mixer/3/fader        |
      Then client A gets only this feedback, in this order
        | feedback                                                         |
        | {"source": "osc", "from": "10.0.0.9", "path": "/mixer/1/fader"}  |
        | {"source": "osc", "from": "10.0.0.9", "path": "/mixer/2/fader"}  |
        | {"source": "osc", "from": "10.0.0.9", "path": "/mixer/3/fader"}  |

    @F-40
    Scenario Outline: Bundles inside of bundles: <depth> levels are <result>
      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends to port 9001 the OSC message /mixer/1/fader inside of <depth> bundles
      Then client A <feedback>

      Examples:
        | depth | result  | feedback                                                                          |
        | 8     | read    | gets the feedback {"source": "osc", "from": "10.0.0.9", "path": "/mixer/1/fader"} |
        | 9     | dropped | gets no feedback                                                                  |

    @F-40
    Scenario: From any sender on any interface
      "from" is the IP address of the device.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device at 10.1.0.9 sends the OSC message /mixer/3/fader with float32 0.5 to port 9001
      Then client A gets the feedback {"source": "osc", "from": "10.1.0.9", "path": "/mixer/3/fader", "value": 0.5}

    Scenario: The port is in use
      The rules for a restart that fails are in the folder 11.

      Given the server runs
      And another program has UDP port 9001 of the server's computer
      When a client sets "/inputs/osc/port" to 9001
      And a client restarts the server
      Then "/info/server/last_restart" has an error with "cannot listen for OSC on UDP port 9001"

  Rule: The WSC address

    @F-40 @F-56
    Scenario: The map of the output is read backwards
      Given the setting "/outputs/osc/map" is [{"address": "audio.channel.INDEX.level", "message": "param", "path": "/ch/{index}/fader"}]
      And the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the OSC message /ch/3/fader with float32 0.5 to port 9001
      Then client A gets the feedback {"source": "osc", "from": "10.0.0.9", "address": "audio.channel.3.level", "value": 0.5}

    @F-56
    Scenario Outline: The entry has a destination: a message from <device>
      The entry matches messages from this address with any port.

      Given the setting "/outputs/osc/map" is [{"address": "audio.level", "message": "param", "destination": "10.0.0.9:8000", "path": "/fader"}]
      And the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device at <device> sends the OSC message /fader with float32 0.5 to port 9001
      Then client A gets the feedback <feedback>

      Examples:
        | device   | feedback                                                                         |
        | 10.0.0.9 | {"source": "osc", "from": "10.0.0.9", "address": "audio.level", "value": 0.5}    |
        | 10.1.0.9 | {"source": "osc", "from": "10.1.0.9", "path": "/fader", "value": 0.5}            |

    @F-40
    Scenario Outline: Without a map entry: <path>
      A path that begins with a WSC domain is read as an address.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the OSC message <path> to port 9001
      Then client A gets the feedback <feedback>

      Examples:
        | path                   | feedback                                                                                      |
        | /lighting/cue/42/START | {"source": "osc", "from": "10.0.0.9", "address": "lighting.cue.42", "action": "start"}        |
        | /audio/channel/3/level | {"source": "osc", "from": "10.0.0.9", "address": "audio.channel.3.level"}                     |
        | /mixer/3/fader         | {"source": "osc", "from": "10.0.0.9", "path": "/mixer/3/fader"}                               |
        | /lighting              | {"source": "osc", "from": "10.0.0.9", "path": "/lighting"}                                    |

  Rule: Arguments

    @F-40
    Scenario Outline: The value of <arguments>
      Without an argument there is no "value", see above.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the OSC message /mixer with <arguments> to port 9001
      Then client A gets the feedback {"source": "osc", "from": "10.0.0.9", "path": "/mixer", "value": <value>}

      Examples:
        | arguments              | value    |
        | int32 5                | 5        |
        | int64 5000000000       | 5000000000 |
        | float32 0.5            | 0.5      |
        | string "on"            | "on"     |
        | the type tag T         | true     |
        | the type tag F         | false    |
        | the type tag N         | null     |
        | the type tag I         | null     |
        | the type tag b         | null     |
        | the type tag t         | null     |
        | int32 1 and string "a" | [1, "a"] |

    @F-44
    Scenario Outline: <message> is <kind>
      A console gets every event, but only the latest one of several values.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends 100 times the OSC message <message> to port 9001
      Then client A gets feedback <count> times

      Examples:
        | message                               | kind     | count    |
        | /mixer/go                             | an event | 100      |
        | /lighting/cue/42/START with int32 1   | an event | 100      |
        | /mixer/3/fader with float32 0.5       | a value  | 1 to 50  |

  Rule: What is dropped

    @D-48
    Scenario Outline: Dropped: <what>
      Given the setting "/inputs/osc/port" is 9001
      And the setting "/limits/osc_path_length" is 16
      And client A is connected
      When a device sends the bytes <bytes> to port 9001
      And a device sends the OSC message /good to port 9001
      Then client A gets only this feedback, in this order
        | feedback                                                |
        | {"source": "osc", "from": "10.0.0.9", "path": "/good"}  |

      Examples:
        | what                                       | bytes                                                          |
        | no OSC                                     | 01020304                                                       |
        | an unknown argument type                   | 2F610000 2C7A0000                                              |
        | an argument that is cut                    | 2F610000 2C690000 0001                                         |
        | a path of 17 bytes, the limit being 16     | 2F616161 61616161 61616161 61616161 61000000 2C000000          |

    @D-48
    Scenario: Dropped: a datagram that fills the receive buffer
      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends an OSC message of 9000 bytes to port 9001
      And a device sends the OSC message /good to port 9001
      Then client A gets only this feedback, in this order
        | feedback                                                |
        | {"source": "osc", "from": "10.0.0.9", "path": "/good"}  |
