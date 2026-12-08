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
#include "Logger.h"
#include "Node.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Timer.h"
#include "Variable.h"


using namespace Minotaur;

const std::string PowHandler::me_ = "PowHandler: ";

  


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
                         double c, RowSide side)
{
  ConstraintPtr row = slot >= 0 ? cd.rows_[slot] : nullptr;
  const bool ge = side == LowerRow || side == EqualRow;
  const bool le = side == UpperRow || side == EqualRow;
  bool ok = side != FreeRow && std::fabs(m) < 1e15 && std::fabs(c) < 1e15;

  if (!ok) {
    // row is not valid (or not wanted) for this box: make it free
    if (row && (row->getLb() > -INFINITY || row->getUb() < INFINITY)) {
      LinearFunctionPtr lf = new LinearFunction();
      lf->addTerm(cd.rov_, 1.0);
      rel->changeConstraint(row, lf, -INFINITY, INFINITY);
    }
    return false;
  }

  LinearFunctionPtr lf = new LinearFunction();
  lf->addTerm(cd.rov_, 1.0);
  if (m != 0.0) {
    lf->addTerm(cd.riv_, -m);
  }
  double lb = ge ? c : -INFINITY;
  double ub = le ? c : INFINITY;

  if (row) {
    rel->changeConstraint(row, lf, lb, ub);
  } else {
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
  return true;
}

void PowHandler::relaxPow_(PowCons &cd, RelaxationPtr rel, bool init)
{
  double l, u;
  double lowerChange, upperChange;
  bool fixed, evenConvex, convex;
  size_t i;

  if (init) {
    cd.riv_ = rel->getVariable(cd.iv_->getIndex());
    cd.rov_ = rel->getVariable(cd.ov_->getIndex());
    cd.lastLb_ = cd.lastUb_ = NAN;
    for (i = 0; i < nRows_; ++i) {
      cd.rows_[i] = 0;
    }
  }

  l = cd.riv_->getLb();
  u = cd.riv_->getUb();
  fixed = (l == u);

  // After moving to a sibling, either bound may move outward.
  // Reuse old rows only while the current interval stays inside the old one.
  // Skip if the box is unchanged, or tightened by at most bTol_ on each side
  // (never for a fixed box, which needs the equality row below).
  if (l == cd.lastLb_ && u == cd.lastUb_) {
    return;
  }
  lowerChange = l - cd.lastLb_;
  upperChange = cd.lastUb_ - u;
  if (!fixed && lowerChange >= 0.0 && lowerChange <= bTol_ &&
      upperChange >= 0.0 && upperChange <= bTol_) {
    return;
  }
  cd.lastLb_ = l;
  cd.lastUb_ = u;

  if (cd.k_ == 1.0) {
    setRow_(cd, rel, 0, 1.0, 0.0, EqualRow);
    return;
  }

  if (fixed) {
    // x is a point: y = f(x). Keep the globally valid tangents.
    setRow_(cd, rel, 0, 0.0, value_(cd, l), EqualRow);
    if (!cd.globTan_) {
      for (i = 1; i < nRows_; ++i) {
        setRow_(cd, rel, i, 0.0, 0.0, FreeRow);
      }
    }
    return;
  }

  evenConvex = (cd.type_ == EvenPower && cd.k_ > 1.0);   // convex on all of R
  if (l >= 0.0 || u <= 0.0 || evenConvex) {
    // one curvature on the box. Curvature on x >= 0 is convex for k >= 1 or
    // k < 0, concave for 0 < k < 1. It is reversed on x <= 0 (even f) or
    // flipped (odd f).
    convex = (cd.k_ >= 1.0 || cd.k_ < 0.0);
    if (cd.type_ == OddPower && l < 0.0) {
      convex = !convex;
    }
    addSecant_(cd, rel, l, u, convex);
    // Globally valid tangents are built only at the root (and later through
    // separation). Otherwise they depend on the box.
    if (init || !cd.globTan_) {
      addLin_(cd, rel, l, u, convex);
    }
    return;
  }
  addMixed_(cd, rel, l, u);
}

void PowHandler::relaxInitInc(RelaxationPtr rel,
                              SolutionPool *,
                              bool *is_inf)
{
  double stime = timer_->query();
  for (PowCons *cd : consd_) {
    relaxPow_(*cd, rel, true);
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
    relaxPow_(*cd, rel, false);
  }

  *is_infeasible = false;
  relTime_ += timer_->query() - stime;
}

void PowHandler::addSecant_(PowCons &cd, RelaxationPtr rel, double l, double u,
                            bool convex)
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
  setRow_(cd, rel, 0, m, c, convex ? UpperRow : LowerRow);
}

void PowHandler::addLin_(PowCons &cd, RelaxationPtr rel, double l, double u,
                         bool convex)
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
      setRow_(cd, rel, i + 1, d, value_(cd, pts[i]) - d * pts[i], convex ? LowerRow : UpperRow);
    } else {
      setRow_(cd, rel, i + 1, 0.0, 0.0, FreeRow);
    }
  }
}

void PowHandler::addMixed_(PowCons &cd, RelaxationPtr rel, double l, double u)
{
  size_t used = 0;
  double ratio = cd.ratio_;

  // chord through two points; free if one is at a default bound
  auto setChord = [&](size_t slot, double firstX, double secondX, RowSide side) {
    if (isDefBnd_(firstX) || isDefBnd_(secondX)) {
      setRow_(cd, rel, slot, 0.0, 0.0, FreeRow);
      return;
    }
    double fa = value_(cd, firstX);
    double m = (value_(cd, secondX) - fa) / (secondX - firstX);
    setRow_(cd, rel, slot, m, fa - m * firstX, side);
  };
  // tangent at x0
  auto setTangent = [&](size_t slot, double x0, RowSide side) {
    if (isDefBnd_(x0)) {
      setRow_(cd, rel, slot, 0.0, 0.0, FreeRow);
      return;
    }
    double d = slope_(cd, x0);
    setRow_(cd, rel, slot, d, value_(cd, x0) - d * x0, side);
  };

  if (cd.type_ == OddPower && cd.k_ > 0.0) {
    // Inflection at 0. Each bounding line goes through one end point (the
    // anchor) and touches the curve at p = -ratio*anchor on the other side of 0.
    // If p is outside the box, the chord of the box is the tight line.
    // k > 1: concave for x < 0, convex for x > 0; k < 1: the other way round.
    double upperAnchor = (cd.k_ > 1.0) ? u : l;   // anchor of the over-estimator for k > 1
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
    setRow_(cd, rel, i, 0.0, 0.0, FreeRow);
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
  assert(std::fabs(degree) > 1e-9);
  Handler::addConstraint(newcon);

  // Try denominators in order to recover p/q in lowest terms.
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

bool PowHandler::propPowBnds_(PowConsPtr cd, bool *changed)
{
  VariablePtr x = (VariablePtr) cd->iv_;   // input variable x
  VariablePtr y = (VariablePtr) cd->ov_;   // output variable y = x^k
  double k = cd->k_;
  double ik = 1.0 / k;
  double xlb = x->getLb();
  double xub = x->getUb();

  // x -> y. Monotone on each side of 0, so the extremes are at the end
  // points, except for the value at 0 of an even f.
  double fl = value_(*cd, xlb), fu = value_(*cd, xub);
  double new_ylb = std::min(fl, fu);
  double new_yub = std::max(fl, fu);
  if (xlb < 0.0 && xub > 0.0) {
    if (k < 0.0) {            // pole at 0
      new_yub = INFINITY;
      if (cd->type_ == OddPower) {
        new_ylb = -INFINITY;
      }
    } else if (cd->type_ != OddPower) {
      new_ylb = 0.0;          // minimum of |x|^k
    }
  }
  if (updatePBnds_(y, new_ylb, new_yub, changed) < 0) {
    return true;
  }

  // y -> x. y bounds are re-read: they may just have been tightened.
  double ylb = y->getLb();
  double yub = y->getUb();
  double new_xlb = -INFINITY, new_xub = INFINITY;

  if (cd->type_ == OddPower) {
    // sign(x) = sign(y)
    if (k > 0.0) {            // increasing
      new_xlb = std::copysign(std::pow(std::fabs(ylb), ik), ylb);
      new_xub = std::copysign(std::pow(std::fabs(yub), ik), yub);
    } else if (ylb > 0.0) {   // y > 0: x > 0, decreasing
      new_xlb = std::pow(yub, ik);
      new_xub = std::pow(ylb, ik);
    } else if (yub < 0.0) {   // y < 0: x < 0
      new_xlb = -std::pow(-yub, ik);
      new_xub = -std::pow(-ylb, ik);
    }
  } else {
    // y = |x|^k >= 0 (> 0 if k < 0)
    if (yub < 0.0 || (k < 0.0 && yub <= 0.0)) {
      return true;
    }
    double a = std::max(ylb, 0.0);
    // |x| <= r (k > 0: y <= yub; k < 0: y >= ylb)
    double r = (k > 0.0) ? std::pow(yub, ik) : std::pow(a, ik);
    // |x| >= q (k > 0: y >= ylb; k < 0: y <= yub)
    double q = (k > 0.0) ? ((a > 0.0) ? std::pow(a, ik) : 0.0)
                         : std::pow(yub, ik);
    new_xub = r;
    new_xlb = (cd->type_ == RootPower) ? q : -r;
    if (cd->type_ == EvenPower) {  // |x| >= q excludes (-q, q): usable if the sign is known
      if (xlb >= 0.0) {
        new_xlb = q;
      } else if (xub <= 0.0) {
        new_xub = -q;
      }
    }
  }
  return updatePBnds_(x, new_xlb, new_xub, changed) < 0;
}

int PowHandler::updatePBnds_(VariablePtr p,
                             double newlb,
                             double newub,
                             bool *changed)
{
  double lb = p->getLb();
  double ub = p->getUb();

#if SPEW
  if (newlb > lb + bTol_ || newub < ub - bTol_) {
    log_->msgStream(LogDebug2) << me_ << "Tightening bounds for: "
                               << p->getName() << " (Index: " << p->getIndex()
                               << ")" << std::endl;
  }
#endif

  if (p->getType() == Binary || p->getType() == ImplBin ||
      p->getType() == Integer || p->getType() == ImplInt) {
    const double nearestLb = std::round(newlb);
    const double nearestUb = std::round(newub);
    newlb = std::fabs(newlb - nearestLb) < bTol_ ? nearestLb : std::ceil(newlb);
    newub = std::fabs(newub - nearestUb) < bTol_ ? nearestUb : std::floor(newub);
  }

  // tighten bounds if possible (counted once per variable)
  bool tightened = false;
  if (newlb > lb) {
    lb = newlb;
    tightened = true;
  }
  if (newub < ub) {
    ub = newub;
    tightened = true;
  }
  if (tightened) {
    *changed = true;
    ++pStats_.vBnd_;
  }

  // infeasibility check
  if (lb > ub + bTol_) {
#if SPEW
    log_->msgStream(LogDebug2) << me_ << "Infeasible bounds for variable "
                               << p->getName() << ": [" << lb << ", " << ub
                               << "]" << std::endl;
#endif
    return -1;
  }

  // Reconcile a small bound conflict accepted by the tolerance above.
  if (lb > ub) {
    double mid = 0.5 * (lb + ub);
    lb = mid;
    ub = mid;
  }

  // apply changes
  if (tightened) {
    p->setLb_(lb);
    p->setUb_(ub);
  }
  return 0;
}

bool PowHandler::addDefaultPowBounds_(PowConsPtr cd, bool *changed)
{
  VariablePtr x = (VariablePtr) cd->iv_;
  double lb = x->getLb();
  double ub = x->getUb();
  double nlb = std::max(lb, LBd_);
  double nub = std::min(ub, UBd_);

  if (cd->type_ == RootPower) {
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

bool PowHandler::presolveNode(RelaxationPtr,
                              NodePtr,
                              SolutionPoolPtr,
                              ModVector &,
                              ModVector &)
{
  return false;
}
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
  double PowHandler::rootInUnit_(double k, bool oddPower)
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
