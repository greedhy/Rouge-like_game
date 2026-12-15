import unittest

from verify_combat_performance import verify_combat_load


class CombatPerformanceTests(unittest.TestCase):
    def test_requires_stable_population_and_real_activity(self):
        roster = {"actor_targets": 4, "mass_targets": 200, "official_mass_targets": 25, "boss": ""}
        before = {"in_wave": True, "actors": 4, "mass": 200, "mage_casts": 0, "stander_casts": 0,
                  "enemy_health_loss": 0, "party_health_loss": 100}
        after = dict(before, mage_casts=7, stander_casts=8, enemy_health_loss=800, party_health_loss=500)
        for sample in (dict(after, mass=199), dict(after, stander_casts=0), dict(after, enemy_health_loss=0)):
            with self.assertRaises(AssertionError):
                verify_combat_load("mass200", roster, before, sample, 6)
        delta = verify_combat_load("mass200", roster, before, after, 6)
        self.assertEqual(delta["party_health_loss"], 400)


if __name__ == "__main__":
    unittest.main()
