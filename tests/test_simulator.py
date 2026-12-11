# SPDX-License-Identifier: MPL-2.0
from pathlib import Path
import json
import sys
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.arm_simulator import Simulator

@unittest.skipUnless((ROOT / 'build/drivemode-simulator.elf').is_file(), 'ARM simulator not built')
class EmulatedScreens(unittest.TestCase):
    def setUp(self): self.sim = Simulator()

    def test_basic_manual_round_trip(self):
        self.assertEqual(self.sim.state()['lines'][0], 'AWD target')
        self.assertEqual(self.sim.choose(1)['lines'][0], 'RWD target')
        self.assertEqual(self.sim.choose(0)['lines'][0], 'AWD target')

    def test_real_controls_locked(self):
        self.sim.reset('basic', demo=False)
        for action in (0, 1):
            state = self.sim.choose(action)
            self.assertEqual(state['dialog']['title'], 'Vehicle control locked')
            self.assertEqual(state['status'], 'Offline')
            self.sim.dismiss()

    def test_live_profile_priority_and_restore(self):
        self.sim.reset('live')
        for _ in range(20):
            self.assertEqual(self.sim.choose(4)['lines'][0], 'RWD target')
            self.assertEqual(self.sim.choose(2)['lines'][0], 'RWD target')
            self.assertEqual(self.sim.choose(3)['lines'][0], 'RWD target')
            self.assertEqual(self.sim.choose(4)['lines'][0], 'AWD target')

    def test_automation_can_be_disabled(self):
        self.sim.reset('live')
        self.sim.choose(1)
        self.assertEqual(self.sim.choose(4)['lines'][0], 'AWD target')
        self.assertEqual(self.sim.choose(1)['lines'][0], 'RWD target')

    def test_faults_clear_state(self):
        for edition, fault_index in [('basic', 4), ('live', 7)]:
            self.sim.reset(edition)
            for fault in ('Timeout', 'ECU refusal', 'Unknown VTG'):
                state = self.sim.choose(fault_index)
                self.assertEqual(state['items'][fault_index]['value'], fault)
                self.assertEqual(state['lines'][0], 'Drive state unknown')
            self.assertEqual(self.sim.choose(fault_index)['items'][fault_index]['value'], 'Target unchanged')
            self.assertEqual(self.sim.choose(fault_index)['lines'][0], 'AWD target')

    def test_basic_rejects_unconfirmed_awd_restore(self):
        self.assertEqual(self.sim.choose(1)['lines'][0], 'RWD target')
        for _ in range(4):
            self.sim.choose(4)
        state = self.sim.choose(0)
        self.assertEqual(state['dialog']['title'], 'Target change unconfirmed')
        self.assertEqual(state['lines'][0], 'RWD target')
        self.sim.dismiss()
        self.sim.choose(4)
        self.assertEqual(self.sim.choose(0)['lines'][0], 'AWD target')

    def test_return_to_vehicle_discards_simulation(self):
        self.sim.choose(1)
        state = self.sim.choose(3)
        self.assertEqual(state['status'], 'Offline')
        self.assertIn('unknown', state['lines'][0])
        self.assertEqual(self.sim.choose(3)['lines'][0], 'AWD target')

    def test_dialog_blocks_background_actions(self):
        state = self.sim.choose(5)
        self.assertEqual(state['dialog']['title'], 'Compatibility')
        self.assertEqual(self.sim.choose(1)['lines'][0], 'AWD target')
        self.sim.dismiss()
        self.assertEqual(self.sim.choose(1)['lines'][0], 'RWD target')

    def test_input_validation(self):
        for index in (-1, 9, '1', None):
            with self.assertRaises(ValueError): self.sim.choose(index)
        with self.assertRaises(ValueError): self.sim.reset('unknown')

if __name__ == '__main__': unittest.main()
