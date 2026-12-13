/////
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file PowHandler.cpp
 * \brief Implement the handler for functions of type y = x^k, k = p/q.
 * \author Neeraj Kumar, IIT Bombay
 */

#include <cassert>
#include <cmath>
#include <algorithm>
#include <iostream>
#include <map>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Constraint.h"
#include "Environment.h"
#include "PowHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "LinConMod.h"
#include "Logger.h"
#include "Node.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Timer.h"
#include "Variable.h"


using namespace Minotaur;

const std::string PowHandler::me_ = "PowHandler: ";

/**
 * Root s in (0,1) of
 *   odd power:  G(s) = k s^(k-1) + (k-1) s^k - 1   (odd x^k, k != 1)
 *   even power:  H(s) = s^k + k s + k - 1           (|x|^k, 0 < k < 1)
 *
 * G: the tangent to x^k at t = -s*a passes through (a, a^k).
 * H: the tangent to |x|^k at -L meets the other branch at x = s*L.
 * Both are strictly monotone on (0,1) and change sign, so the root is
 * unique, and the sign as s -> 0 is known analytically. Bisection on that
 * bracket never evaluates the end points (where s^(k-1) may blow up).
 * Called once per constraint, not per node.
 */
double PowHandler::rootInUnit_(double k, bool oddPower) const
{
  bool negAtZero = oddPower ? (k > 1.0) : true;
  double lo = 0.0, hi = 1.0;
  for (int i = 0; i < 200; ++i) {
    double mid = 0.5 * (lo + hi);
    if (mid <= lo || mid >= hi) {
      break;                       // interval exhausted at double precision
    }
    double g = oddPower
                   ? k * std::pow(mid, k - 1.0) +
                         (k - 1.0) * std::pow(mid, k) - 1.0
                   : std::pow(mid, k) + k * mid + k - 1.0;
    if ((g < 0.0) == negAtZero) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return 0.5 * (lo + hi);
}


PowHandler::PowHandler(EnvPtr env, ProblemPtr problem)
  : bStats_(),
    pStats_(),
    sStats_(),
    LBd_(-1e6),
    UBd_(1e6),
    bTol_(1e-4),
    aTol_(1e-6),
    fTol_(1e-5),
    zTol_(1e-6),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
{
  setModFlags(true, true);
}

PowHandler::~PowHandler()
{
  for (PowCons *cd : consd_) {
    delete cd;
  }
}

double PowHandler::value_(const PowCons &cd, double x) const
{
  double v = std::pow(std::fabs(x), cd.k_);
  return (x < 0.0 && cd.type_ == OddPower) ? -v : v;
}

double PowHandler::slope_(const PowCons &cd, double x) const
{
  double d = cd.k_ * std::pow(std::fabs(x), cd.k_ - 1.0);
  return (x < 0.0 && cd.type_ == EvenPower) ? -d : d;
}

bool PowHandler::setRow_(PowCons &cd, RelaxationPtr rel, int slot, double m,
                         double c, RowSide side, ModVector *mods)
{
  ConstraintPtr row = slot >= 0 ? cd.rows_[slot] : nullptr;
  const bool ge = side == LowerRow || side == EqualRow;
  const bool le = side == UpperRow || side == EqualRow;
  bool ok = side != FreeRow && std::fabs(m) < 1e15 && std::fabs(c) < 1e15;

  if (slot < 0 && !ok) {
    return false;
  }
  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(cd.rov_, 1.0);
  if (ok && m != 0.0) {
    lf->addTerm(cd.riv_, -m);
    ok = (lf->getWeight(cd.riv_) == -m);
  }
  const double lb = ok && ge ? c : -INFINITY;
  const double ub = ok && le ? c : INFINITY;
  if (slot < 0 && !ok) {
    delete lf;
    return false;
  }
  if (row && row->getLb() == lb && row->getUb() == ub &&
      row->getLinearFunction()->getWeight(cd.riv_) == lf->getWeight(cd.riv_)) {
    delete lf;
  } else if (row) {
    assert(mods);
    LinConModPtr mod = new LinConMod(row, lf, lb, ub);
    mod->applyToProblem(rel);
    mods->push_back(mod);
  } else {
    assert(!mods || slot < 0);
    ConstraintPtr con = rel->newConstraint(new Function(lf), lb, ub);
    if (slot >= 0) {
      cd.rows_[slot] = con;
    }
  }
#if SPEW
  log_->msgStream(LogDebug1) << me_ << cd.rov_->getName() << " - " << m << " "
                             << cd.riv_->getName() << (ge ? " >= " : "")
                             << (le ? " <= " : "") << c << " (slot " << slot
                             << ")" << std::endl;
#endif
  return ok;
}

void PowHandler::relaxPow_(PowCons &cd, RelaxationPtr rel, bool init, ModVector *mods)
{
  if (init) {
    cd.riv_ = rel->getVariable(cd.iv_->getIndex());
    cd.rov_ = rel->getVariable(cd.ov_->getIndex());
    for (size_t i = 0; i < nRows_; ++i) {
      cd.rows_[i] = 0;
    }
  }

  double l = cd.riv_->getLb();
  double u = cd.riv_->getUb();
  bool fixed = (l == u);

  if (cd.k_ == 1.0) {
    setRow_(cd, rel, 0, 1.0, 0.0, EqualRow, mods);
    return;
  }

  if (fixed) {
    // x is a point: y = f(x). Keep the globally valid tangents.
    setRow_(cd, rel, 0, 0.0, value_(cd, l), EqualRow, mods);
    if (!cd.globTan_) {
      for (size_t s = 1; s < nRows_; ++s) {
        setRow_(cd, rel, s, 0.0, 0.0, FreeRow, mods);
      }
    }
    return;
  }

  bool evenConvex = (cd.type_ == EvenPower && cd.k_ > 1.0);   // convex on all of R
  if (l >= 0.0 || u <= 0.0 || evenConvex) {
    // one curvature on the box. Curvature on x >= 0 is convex for k >= 1 or
    // k < 0, concave for 0 < k < 1. It is mirrored on x <= 0 (even f) or
    // flipped (odd f).
    bool convex = (cd.k_ >= 1.0 || cd.k_ < 0.0);
    if (cd.type_ == OddPower && l < 0.0) {
      convex = !convex;
    }
    addSecant_(cd, rel, l, u, convex, mods);
    // Build globally valid tangents at the root (and
    // later through separation). Otherwise they depend on the box.
    if (init || !cd.globTan_) {
      addLin_(cd, rel, l, u, convex, mods);
    }
    return;
  }
  addMixed_(cd, rel, l, u, mods);
}

void PowHandler::relaxInitInc(RelaxationPtr rel,
                              SolutionPool *,
                              bool *is_inf)
{
  double stime = timer_->query();
  for (PowCons *cd : consd_) {
    relaxPow_(*cd, rel, true);
    // Reserve inactive rows so a child can activate and undo them.
    for (size_t slot = 0; slot < nRows_; ++slot) {
      if (!cd->rows_[slot]) {
        setRow_(*cd, rel, slot, 0.0, 0.0, FreeRow);
      }
    }
  }
  *is_inf = false;
  relTime_ += timer_->query() - stime;
}

void PowHandler::relaxNodeInc(NodePtr node,
                              RelaxationPtr rel,
                              bool *is_infeasible)
{
  double stime = timer_->query();
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "Updating pow relaxation for node "
                             << node->getId() << std::endl;
#endif

  for (PowCons *cd : consd_) {
#if SPEW
    log_->msgStream(LogDebug1) << me_ << "node " << node->getId() << " "
        << cd->riv_->getName() << " box=[" << cd->riv_->getLb() << ","
        << cd->riv_->getUb() << "]" << std::endl;
#endif
    if (modRel_) {
      ModVector mods;
      relaxPow_(*cd, rel, false, &mods);
      for (ModificationPtr mod : mods) {
        node->addRMod(mod);
      }
    }
  }

  *is_infeasible = false;
  relTime_ += timer_->query() - stime;
}

void PowHandler::addSecant_(PowCons &cd, RelaxationPtr rel, double l, double u,
                            bool convex, ModVector *mods)
{
  double fl = value_(cd, l);
  double fu = value_(cd, u);
  double m = 0.0, c;

  if (isDefBnd_(l) || isDefBnd_(u)) {
    // chord to a default bound is meaningless (and badly scaled): use the
    // extreme value at the end points instead. Valid because a convex
    // function has its maximum, a concave one its minimum, at an end point.
    c = convex ? std::max(fl, fu) : std::min(fl, fu);
  } else {
    m = (fu - fl) / (u - l);
    c = fl - m * l;
  }
  setRow_(cd, rel, 0, m, c, convex ? UpperRow : LowerRow, mods);
}

void PowHandler::addLin_(PowCons &cd, RelaxationPtr rel, double l, double u,
                         bool convex, ModVector *mods)
{
  double a = l, b = u, pts[3];
  size_t n = 0;

  // slope of x^k is infinite at 0 for k < 1: stay zTol_ away from it
  if (cd.k_ < 1.0) {
    if (l >= 0.0) {
      a = std::max(a, zTol_);
    } else if (u <= 0.0) {
      b = std::min(b, -zTol_);
    }
  }
  if (a <= u && !isDefBnd_(a)) {
    pts[n++] = a;
  }
  if (b >= l && !isDefBnd_(b)) {
    pts[n++] = b;
  }
  if (n == 2) {
    // third point: intersection of the tangents at a and b, 5% inside
    double d1 = slope_(cd, a), d2 = slope_(cd, b);
    double xi = 0.5 * (a + b);
    if (std::fabs(d1 - d2) > 1e-12) {
      xi = (value_(cd, b) - value_(cd, a) - b * d2 + a * d1) / (d1 - d2);
    }
    if (!(xi > a && xi < b)) {
      xi = 0.5 * (a + b);
    }
    double gap = 0.05 * (b - a);
    pts[n++] = std::min(std::max(xi, a + gap), b - gap);
  }

  for (size_t i = 0; i < 3; ++i) {
    if (i < n) {
      double d = slope_(cd, pts[i]);
      setRow_(cd, rel, i + 1, d, value_(cd, pts[i]) - d * pts[i], convex ? LowerRow : UpperRow, mods);
    } else {
      setRow_(cd, rel, i + 1, 0.0, 0.0, FreeRow, mods);
    }
  }
}

void PowHandler::addMixed_(PowCons &cd, RelaxationPtr rel, double l, double u, ModVector *mods)
{
  size_t used = 0;
  double ratio = cd.ratio_;

  // chord through two points; free if one is at a default bound
  auto setChord = [&](size_t slot, double firstX, double secondX, RowSide side) {
    if (isDefBnd_(firstX) || isDefBnd_(secondX)) {
      setRow_(cd, rel, slot, 0.0, 0.0, FreeRow, mods);
      return;
    }
    double fa = value_(cd, firstX);
    double m = (value_(cd, secondX) - fa) / (secondX - firstX);
    setRow_(cd, rel, slot, m, fa - m * firstX, side, mods);
  };
  // tangent at x0
  auto setTangent = [&](size_t slot, double x0, RowSide side) {
    if (isDefBnd_(x0)) {
      setRow_(cd, rel, slot, 0.0, 0.0, FreeRow, mods);
      return;
    }
    double d = slope_(cd, x0);
    setRow_(cd, rel, slot, d, value_(cd, x0) - d * x0, side, mods);
  };

  if (cd.type_ == OddPower && cd.k_ > 0.0) {
    // Inflection at 0. Each bounding line goes through one end point (the
    // anchor) and touches the curve at p = -ratio*anchor on the other side of 0.
    // If p is outside the box, the chord of the box is the tight line.
    // k > 1: concave for x < 0, convex for x > 0; k < 1: the other way round.
    double upperAnchor = (cd.k_ > 1.0) ? u : l;   // anchor of the over-estimator
    double lowerAnchor = (cd.k_ > 1.0) ? l : u;   // anchor of the under-estimator
    setChord(0, upperAnchor, std::min(std::max(-ratio * upperAnchor, l), u), UpperRow);
    setChord(1, lowerAnchor, std::min(std::max(-ratio * lowerAnchor, l), u), LowerRow);
    used = 2;
  } else if (cd.type_ == EvenPower && cd.k_ > 0.0) {
    // |x|^k, k < 1: cusp at 0, concave on each side.
    // Under-estimator: chords (l,f(l))-(0,0) and (0,0)-(u,f(u)).
    setChord(0, l, 0.0, LowerRow);
    setChord(1, 0.0, u, LowerRow);
    // Over-estimator: from the longer side, the tangent at its end point if
    // it stays above the curve over the whole box, else the chord of the box.
    double L = -l;
    bool tangent;
    double anchor;
    if (L > u) {
      anchor = l;
      tangent = (-ratio * l >= u);
    } else {
      anchor = u;
      tangent = (ratio * u >= L);
    }
    if (tangent) {
      setTangent(2, anchor, UpperRow);
    } else {
      setChord(2, l, u, UpperRow);
    }
    used = 3;
  }
  // With a negative power and zero inside the interval, leave all rows free.
  // Disable any unused rows left by the previous node.

  for (size_t i = used; i < nRows_; ++i) {
    setRow_(cd, rel, i, 0.0, 0.0, FreeRow, mods);
  }
}

double PowHandler::getViol_(const PowCons &cd, const double *x) const
{
  double xval = x[cd.riv_->getIndex()];
  double fhat = x[cd.rov_->getIndex()];

  // inside the guard around the pole: outside the domain
  if (cd.k_ < 0.0 && std::fabs(xval) < 0.5 * zTol_) {
    return 1e9;
  }

  double fval = value_(cd, xval);
  if (!std::isfinite(fval)) {
    return 1e9;
  }
  double absViol = std::fabs(fhat - fval);
  double relViol = absViol;

  if (std::fabs(fval) + absViol > 1.0) {
    relViol = absViol / (std::fabs(fval) + absViol);
  }
  return relViol;
}

void PowHandler::addCut_(PowCons &cd, double xval, double yval,
                         RelaxationPtr rel, bool &ifcuts)
{
  // Global tangents: convex for k >= 1 or k < 0, concave for 0 < k < 1 (on all of the domain)
  bool convex = (cd.k_ >= 1.0 || cd.k_ < 0.0);
  double fv = value_(cd, xval);
  double viol = convex ? fv - yval : yval - fv;

  ifcuts = (viol > aTol_);
  if (ifcuts) {
    double d = slope_(cd, xval);
    ifcuts = setRow_(cd, rel, -1, d, fv - d * xval, convex ? LowerRow : UpperRow);
#if SPEW
    log_->msgStream(LogDebug1) << me_ << "Separation cut added for violation "
                               << viol << " (Threshold was " << aTol_ << ")"
                               << std::endl;
#endif
  }
}

void PowHandler::addConstraint(ConstraintPtr newcon,
                               ConstVariablePtr ivar,
                               ConstVariablePtr ovar,
                               double degree,
                               char sense)
{
  assert(sense == 'E');   // transformed problem has only equalities
  (void) sense;
  assert(std::fabs(degree) > 1e-9);
  Handler::addConstraint(newcon);

  // Try denominators in order to recover p/q in lowest terms.
  // If none matches, use the nonnegative domain.
  long p = 1, q = 2;
  for (long d = 1; d <= 1000; ++d) {
    double pd = degree * (double) d;
    double r = std::floor(pd + 0.5);
    if (std::fabs(pd - r) <= 1e-9) {
      p = (long) r;
      q = d;
      break;
    }
  }

  PowCons *cd = new PowCons(newcon, ivar, ovar, degree);
  if (q % 2 == 0) {
    cd->type_ = RootPower;
  } else {
    cd->type_ = (p % 2 != 0) ? OddPower : EvenPower;
  }
  cd->globTan_ = (cd->type_ == RootPower) || (cd->type_ == EvenPower && degree > 1.0);
  if (cd->type_ == OddPower && degree > 0.0 && degree != 1.0) {
    cd->ratio_ = rootInUnit_(degree, true);
  } else if (cd->type_ == EvenPower && degree > 0.0 && degree < 1.0) {
    cd->ratio_ = rootInUnit_(degree, false);
  }
  consd_.push_back(cd);
}


bool PowHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr, bool &,
                            double &inf_meas)
{
  const double *x = sol->getPrimal();
  bool isfeas = true;
  inf_meas = 0.0;

  for (PowCons *cd : consd_) {
    double viol = getViol_(*cd, x);
    if (viol > fTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Power constraint violated: ";
      cd->con_->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}

void PowHandler::separate(ConstSolutionPtr sol, NodePtr, RelaxationPtr rel,
                          CutManager *, SolutionPoolPtr, ModVector &,
                          ModVector &, bool *sol_found, SeparationStatus *)
{
  double stime = timer_->query();
  const double *x = sol->getPrimal();
  ++sStats_.iters_;
  *sol_found = false;

  for (PowCons *cd : consd_) {
    // A cut added here stays in the LP when we move to a sibling.
    if (!cd->globTan_) {
      continue;
    }
    double xval = x[cd->riv_->getIndex()];
    double yval = x[cd->rov_->getIndex()];
    if (isDefBnd_(xval) || (cd->k_ < 1.0 && std::fabs(xval) < zTol_)) {
      continue;
    }
    bool added = false;
    addCut_(*cd, xval, yval, rel, added);
    if (added) {
      ++sStats_.tanCuts_;
    }
  }
  sStats_.time_ += timer_->query() - stime;
}

void PowHandler::getBranchingCandidates(RelaxationPtr,
                                        const DoubleVector &x,
                                        ModVector &,
                                        BrVarCandSet &cands,
                                        BrCandVector &,
                                        bool &is_inf)
{
  std::map<ConstVariablePtr, double> allCands;

  is_inf = false;
  for (PowCons *entry : consd_) {
    PowCons &cd = *entry;
    double curviol = getViol_(cd, &x[0]);
    if (curviol > fTol_) {
#if SPEW
      log_->msgStream(LogDebug1)
          << "branching candidate for x^k: " << cd.iv_->getName()
          << " value = " << x[cd.riv_->getIndex()]
          << " aux var: " << cd.ov_->getName()
          << " value = " << x[cd.rov_->getIndex()]
          << " violation = " << curviol << std::endl;
#endif
      allCands[cd.riv_] += curviol;
    }
  }

  for (const auto &candidate : allCands) {
    BrVarCandPtr br_can = new BrVarCand(
        candidate.first, candidate.first->getIndex(), candidate.second,
        candidate.second);
    cands.insert(br_can);
  }
}

void PowHandler::getBrBnds_(VariablePtr v, double xval, double &dn,
                         double &up) const
{
  double lb = v->getLb();
  double ub = v->getUb();

  // Split at zero to give each child one side of the curve.
  // For negative powers leave a small gap around zero.
  if (lb < 0.0 && ub > 0.0) {
    bool zero = false, pole = false;
    for (const PowCons *cd : consd_) {
      if (cd->riv_ == v && !cd->globTan_) {
        zero = true;
        if (cd->k_ < 0.0) {
          pole = true;
        }
      }
    }
    if (zero) {
      dn = pole ? -zTol_ : 0.0;
      up = pole ? zTol_ : 0.0;
      return;
    }
  }

  // LP value pushed 10% inside the bounds
  double minFromBds = 0.1;
  double len = ub - lb;
  double value = xval;

  if (value < lb + minFromBds * len) {
    value = lb + minFromBds * len;
  } else if (value > ub - minFromBds * len) {
    value = ub - minFromBds * len;
  }
  if (!(value > lb + 1e-8 && value < ub - 1e-8)) {
    std::cerr << me_ << "Warning!  Branching on variable with bounds/value: [" << lb
              << " , " << value << "  " << ub << " ]" << std::endl;
  }
  dn = up = value;
}

ModificationPtr PowHandler::getBrMod(BrCandPtr cand,
                                     DoubleVector &x,
                                     RelaxationPtr,
                                     BranchDirection brdir)
{
  LinModsPtr lmods = new LinMods();
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();
  double dn, up;
  getBrBnds_(v, x[v->getIndex()], dn, up);

  VarBoundModPtr bmod = new VarBoundMod(
      v, (brdir == DownBranch) ? Upper : Lower,
      (brdir == DownBranch) ? dn : up);
  lmods->insert(bmod);
  return lmods;
}

Branches PowHandler::getBranches(BrCandPtr cand,
                                 DoubleVector &x,
                                 RelaxationPtr rel,
                                 SolutionPoolPtr)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();   // relaxation variable
  VariablePtr v2 = 0;                // original variable
  double dn, up;
  VarBoundModPtr mod;
  Branches branches = new BranchPtrVector();

  getBrBnds_(v, x[v->getIndex()], dn, up);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "getBranches: " << v->getName()
      << " modProb_=" << modProb_ << " modRel_=" << modRel_
      << " box=[" << v->getLb() << "," << v->getUb() << "]"
      << " x*=" << x[v->getIndex()] << " dn=" << dn << " up=" << up
      << std::endl;
#endif

  // Down branch
  BranchPtr branch = new Branch();
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = new VarBoundMod(v2, Upper, dn);
    branch->addPMod(mod);
  }
  // The LP works on the relaxation variable, so always tighten it here. If
  // the framework also updates it from the problem mods the change is the
  // same bound twice, which is harmless.
  mod = new VarBoundMod(v, Upper, dn);
  branch->addRMod(mod);
  branch->setActivity(dn);
  branches->push_back(branch);

  // Up branch
  branch = new Branch();
  if (modProb_) {
    mod = new VarBoundMod(v2, Lower, up);
    branch->addPMod(mod);
  }
  mod = new VarBoundMod(v, Lower, up);
  branch->addRMod(mod);
  branch->setActivity(up);
  branches->push_back(branch);

  vcand->setNumBranches(2);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "branching on " << v->getName()
                             << " <= " << dn << " or >= " << up << std::endl;
#endif
  return branches;
}

// Bounds here are magnitudes. At zero, a negative exponent has limit +inf.
void PowHandler::powRange_(double lb, double ub, long double k, double &rlb,
                           double &rub) const
{
  const double l = k > 0 ? lb : ub;
  const double u = k > 0 ? ub : lb;
  const double lo = std::pow(static_cast<long double>(l), k);
  const double hi = std::pow(static_cast<long double>(u), k);
  rlb = std::max(0.0, std::nextafter(lo, -INFINITY));
  rub = std::nextafter(hi, INFINITY);
}

void PowHandler::roundIntBnds_(VariablePtr v, double &lb, double &ub) const
{
  const VariableType t = v->getType();
  if (t == Binary || t == ImplBin || t == Integer || t == ImplInt) {
    if (std::isfinite(lb)) {
      const double n = std::round(lb);
      lb = std::abs(lb - n) < bTol_ ? n : std::ceil(lb);
    }
    if (std::isfinite(ub)) {
      const double n = std::round(ub);
      ub = std::abs(ub - n) < bTol_ ? n : std::floor(ub);
    }
  }
}

void PowHandler::applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb,
                                double ub, ModVector &mods, bool *changed)
{
  if (lb > v->getLb()) {
    VarBoundModPtr m = new VarBoundMod(v, Lower, lb);
    m->applyToProblem(p);
    mods.push_back(m);
    *changed = true;
  }
  if (ub < v->getUb()) {
    VarBoundModPtr m = new VarBoundMod(v, Upper, ub);
    m->applyToProblem(p);
    mods.push_back(m);
    *changed = true;
  }
}

bool PowHandler::propPowBnds_(PowConsPtr cd, bool *changed, RelaxationPtr rel,
                              ModVector *pmods, ModVector *rmods)
{
  VariablePtr x = cd->iv_, y = cd->ov_;
  VariablePtr rx = rel ? rel->getRelaxationVar(x) : x;
  VariablePtr ry = rel ? rel->getRelaxationVar(y) : y;
  double xl = rx->getLb(), xu = rx->getUb();
  double yl = ry->getLb(), yu = ry->getUb();
  if (rel && modProb_) {
    xl = std::max(xl, x->getLb());
    xu = std::min(xu, x->getUb());
    yl = std::max(yl, y->getLb());
    yu = std::min(yu, y->getUb());
  }

  double nxl = INFINITY, nxu = -INFINITY, nyl = INFINITY, nyu = -INFINITY;
  const bool pole = cd->k_ < 0.0;
  for (int sign : {1, -1}) {
    if (sign < 0 && cd->type_ == RootPower) {
      continue;
    }
    const bool negY = sign < 0 && cd->type_ == OddPower;
    double ml = sign < 0 ? -xu : xl, mu = sign < 0 ? -xl : xu;   // |x| range
    double vl = negY ? -yu : yl, vu = negY ? -yl : yu;           // y magnitude
    double rl, ru, tl, tu;
    // Retain this handler's guard when the input is restricted to one side.
    const bool oneSide = cd->type_ == RootPower || xl >= 0 || xu <= 0;
    ml = std::max(ml, pole && oneSide ? zTol_ : 0.0);
    vl = std::max(vl, 0.0);
    if (ml > mu || vl > vu || (pole && (mu == 0 || vu == 0))) {
      continue;
    }
    powRange_(ml, mu, cd->k_, rl, ru);
    vl = std::max(vl, rl);
    vu = std::min(vu, ru);
    if (vl > vu) {
      continue;
    }
    powRange_(vl, vu, 1.0L / cd->k_, rl, ru);
    ml = std::max(ml, rl);
    mu = std::min(mu, ru);
    if (ml > mu) {
      continue;
    }
    double bxl = sign < 0 ? -mu : ml, bxu = sign < 0 ? -ml : mu;
    double byl = negY ? -vu : vl, byu = negY ? -vl : vu;
    tl = bxl;
    tu = bxu;
    roundIntBnds_(x, tl, tu);
    bxl = std::max(bxl, tl);
    bxu = std::min(bxu, tu);
    tl = byl;
    tu = byu;
    roundIntBnds_(y, tl, tu);
    byl = std::max(byl, tl);
    byu = std::min(byu, tu);
    if (bxl > bxu || byl > byu) {
      continue;
    }
    nxl = std::min(nxl, bxl);
    nxu = std::max(nxu, bxu);
    nyl = std::min(nyl, byl);
    nyu = std::max(nyu, byu);
  }
  if (x == y) {
    nxl = nyl = std::max(nxl, nyl);
    nxu = nyu = std::min(nxu, nyu);
  }
  if (nxl > nxu) {
    return true;
  }
  if (!rel) {
    return updatePBnds_(x, nxl, nxu, changed) < 0 ||
           updatePBnds_(y, nyl, nyu, changed) < 0;
  }
  if (modProb_) {
    applyNodeBnds_(x, p_, nxl, nxu, *pmods, changed);
    applyNodeBnds_(y, p_, nyl, nyu, *pmods, changed);
  }
  if (modRel_) {
    applyNodeBnds_(rx, rel, nxl, nxu, *rmods, changed);
    applyNodeBnds_(ry, rel, nyl, nyu, *rmods, changed);
  }
  return false;
}

int PowHandler::updatePBnds_(VariablePtr p, double lb, double ub, bool *changed)
{
  double rl = lb, ru = ub;
  roundIntBnds_(p, rl, ru);
  lb = std::max(p->getLb(), rl);
  ub = std::min(p->getUb(), ru);
  if (lb > ub) {
    return -1;
  }
  if (lb > p->getLb() || ub < p->getUb()) {
    p->setLb_(lb);
    p->setUb_(ub);
    *changed = true;
    ++pStats_.vBnd_;
  }
  return 0;
}

bool PowHandler::addDefaultPowBounds_(PowConsPtr cd, bool *changed)
{
  VariablePtr x = (VariablePtr) cd->iv_;
  double lb = x->getLb();
  double ub = x->getUb();
  double nlb = std::isfinite(lb) ? lb : LBd_;
  double nub = std::isfinite(ub) ? ub : UBd_;  if (cd->type_ == RootPower) {
    // x^(p/q), q even: x >= 0 (x > 0 for k < 0)
    nlb = std::max(nlb, (cd->k_ < 0.0) ? zTol_ : 0.0);
  } else if (cd->k_ < 0.0) {
    // pole at 0: keep |x| >= zTol_ on a box that lies on one side of 0
    if (nlb >= 0.0) {
      nlb = std::max(nlb, zTol_);
    } else if (nub <= 0.0) {
      nub = std::min(nub, -zTol_);
    }
  }
  if (lb < LBd_) {
    ++bStats_.dlb_;
  }
  if (ub > UBd_) {
    ++bStats_.dub_;
  }
  if (nlb > lb || nub < ub) {
    return updatePBnds_(x, nlb, nub, changed) < 0;
  }
  return false;
}

bool PowHandler::varBndsFromCons_(bool *changed)
{
  for (PowCons *cd : consd_) {
    if (addDefaultPowBounds_(cd, changed) || propPowBnds_(cd, changed)) {
      return true;
    }
  }
  return false;
}

SolveStatus PowHandler::presolve(PreModQ *, bool *changed, Solution **)
{
  double stime = timer_->query();
  ++pStats_.iters_;
  *changed = false;
  bool inf = varBndsFromCons_(changed);
  pStats_.time_ += timer_->query() - stime;
  return inf ? SolvedInfeasible : Finished;
}

bool PowHandler::presolveNode(RelaxationPtr rel, NodePtr, SolutionPoolPtr,
                              ModVector &p_mods, ModVector &r_mods)
{
  // Cyclic equalities can converge slowly. Each completed pass is valid.
  for (unsigned pass = 0; pass < 32; ++pass) {
    bool changed = false;
    for (PowCons *cd : consd_) {
      if (propPowBnds_(cd, &changed, rel, &p_mods, &r_mods)) {
        return true;
      }
    }
    if (!changed) {
      break;
    }
  }
  if (modRel_) {
    for (PowCons *cd : consd_) {
      relaxPow_(*cd, rel, false, &r_mods);
    }
  }
  return false;
}

std::string PowHandler::getName() const
{
  return "PowHandler (Handling x^k terms).";
}

void PowHandler::writeStats(std::ostream &out) const
{
  std::streamsize p = out.precision(6);
  out << me_ << "Statistics for presolve by PowHandler:" << std::endl
      << me_ << "Number of iterations            = " << pStats_.iters_ << std::endl
      << me_ << "Number of power constraints     = " << consd_.size() << std::endl
      << me_ << "Times variables tightened       = " << pStats_.vBnd_ << std::endl
      << me_ << "Time taken in presolve          = " << pStats_.time_ << std::endl
      << me_ << "Variables given default lb      = " << bStats_.dlb_ << std::endl
      << me_ << "Variables given default ub      = " << bStats_.dub_ << std::endl;

  out << me_ << "Statistics for relaxation by PowHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl;

  out << me_ << "Statistics for separation by PowHandler:" << std::endl
      << me_ << "Number of calls to separate     = " << sStats_.iters_ << std::endl
      << me_ << "Number of tangent cuts added    = " << sStats_.tanCuts_ << std::endl
      << me_ << "Time taken in separation        = " << sStats_.time_ << std::endl;
  out.precision(p);
}
