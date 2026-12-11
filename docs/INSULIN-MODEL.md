# Insulin and glucose model used by bolusguard

**Insulin on board.** Each accepted bolus decays along an exponential activity curve with a peak
time `peak_min` and a duration of action `dia_min` (`iob_fraction` in `src/core/insulin.cpp`):

    tau = tp (1 - tp/td) / (1 - 2 tp/td)
    a   = 2 tau / td
    S   = 1 / (1 - a + (1 + a) exp(-td/tau))
    IOB(t) = 1 - S (1 - a) ((t^2 / (tau td (1 - a)) - t/tau - 1) exp(-t/tau) + 1)

This is the exponential model used in the open-source oref0 and Loop projects; the code here is a
fresh implementation of the formula. The replay patients used regular human insulin (Novolin R),
so the profiles use `dia_min = 360`, `peak_min = 150`. Only bolus insulin counts; basal is covered by
its own hard limit and the 24-hour total.

**Patient factors.** From each recording's total daily dose (TDD: basal per recorded day plus boluses per day that has pump boluses), using the rules collected in
Nutrients 2018 (PMC5793337): insulin sensitivity = 1500 / TDD mg/dL per unit (regular insulin),
carb ratio = 500 / TDD g per unit (`tools/make_profiles.py`). Boluses are averaged only over days
with pump boluses, because several recordings have days without pump entries.

**Projected glucose** is checked for every bolus.

- Carbs declared in grams, 0 for a correction, or not declared at all (counted as 0):

      projected = glucose + (carbs + carbs still absorbing) * ISF / ICR - (unmatched IOB + bolus) * ISF

- A meal of uncounted size (explicit flag): refused during a low suspend; needs glucose >=
  `meal_min_bg_mgdl` (80); the bolus may be at most `max_uncounted_meal_cu` (profiles: 0.3 x daily dose)
  at or above `uncounted_full_cap_bg_mgdl` (150), falling linearly to a quarter of that at 80 mg/dL.
  The bolus is assumed to cover its meal, so

      projected = glucose + carbs still absorbing * ISF / ICR - unmatched IOB * ISF

"Unmatched IOB" is insulin on board minus the part of each uncounted meal bolus still matched by its
meal: per dose, the smaller of the insulin still active and the meal's carbs still to absorb (linear
over `carb_absorb_min`, 180 min). Once the carbs are absorbed, what remains of that insulin counts
like any other (`BolusLedger::matched_cu`). The hard limits still count all insulin. Carbs declared
in grams absorb linearly over `carb_absorb_min` (180). After a supervisor restart all rebuilt
insulin counts as unmatched.

**Independent recomputation** of calculator boluses uses the standard formula
`carbs/ICR + (glucose - target)/ISF - IOB` (Zhu et al., Sensors 2020, PMC7570884, Eq. 4) with
bolusguard's own IOB; the calculator may be lower, but not higher than that plus max(0.5 U, 20%).

**Low suspend.** Least-squares slope over the sensor readings of the last 40 minutes, projected
30 minutes ahead. Suspend at or below 70 mg/dL, or when 80 mg/dL or less is predicted; resume after at
least 30 minutes once glucose is at least 90 and not predicted lower; never suspend longer than 120
minutes without an alarm. All thresholds are profile keys.
