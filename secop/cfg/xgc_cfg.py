# Frappy configuration for one xGC exchange gas controller.
#
# Set the board's address in XGC_URI (or edit the default below): the
# address shown on the board's screen, port 5025. The board takes one
# connection at a time, so close any terminal or logger on port 5025 first.

import os

Node('xgc.cryostat',
     'xGC exchange gas controller',
     'tcp://10768',
)

Mod('xgc_io',
    'frappy_xgc.xgc.XgcIO',
    'text link to the xGC',
    uri=os.environ.get('XGC_URI', 'tcp://192.168.1.101:5025'),
    export=False,   # no raw text commands over SECoP
)

Mod('mode',
    'frappy_xgc.xgc.Mode',
    'the controller mode; writing it starts a mode, IDLE ends it',
    io='xgc_io',
    pollinterval=1,
)

Mod('sample_space',
    'frappy_xgc.xgc.SampleSpace',
    'sample space pressure, the Low temp setpoint and the gauge model',
    io='xgc_io',
    pollinterval=1,
    slowinterval=10,   # the gauge model
)

Mod('pump_line',
    'frappy_xgc.xgc.PumpLine',
    'pump line pressure',
    io='xgc_io',
    pollinterval=1,
)

Mod('helium_valve',
    'frappy_xgc.xgc.HeliumValve',
    'helium valve opening',
    io='xgc_io',
    pollinterval=1,
)

Mod('pump_valve',
    'frappy_xgc.xgc.PumpValve',
    'pump valve position',
    io='xgc_io',
    pollinterval=1,
)

Mod('system',
    'frappy_xgc.xgc.System',
    'the whole controller: faults, reset, turn on, helium supply, clock, event log, firmware version, run time',
    io='xgc_io',
    pollinterval=1,    # the faults and the helium supply (the newest event every 5 s)
    slowinterval=10,   # the clock, the firmware version and the run time
)
