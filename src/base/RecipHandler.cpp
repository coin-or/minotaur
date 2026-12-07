///
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file RecipHandler.cpp
 * \brief Implement the handler for functions of type
 * y = 1/x.
 * \author Neeraj Kumar, IIT Bombay
 */

#include <cmath>
#include <iostream>
#include <algorithm>
#include <map>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Environment.h"
#include "RecipHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "Logger.h"
#include "Node.h"
#include "QuadraticFunction.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Variable.h"
using namespace Minotaur;

const std::string RecipHandler::me_ = "RecipHandler: ";

RecipHandler::RecipHandler(EnvPtr env, ProblemPtr problem)
  : pStats_(),
    sStats_(),
    LBd_(1e-6),
    UBd_(1e15),
    tMin_(1e-3),
    tMax_(1e6),
    eTol_(1e-5),
    vTol_(1e-6),
    p_(problem),
    log_(env->getLogger()),
    timer_(env->getTimer()),
    relTime_(0.0)
{
}


RecipHandler::~RecipHandler()
{
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

void RecipHandler::addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                                 ConstVariablePtr ovar, char)
{
  Handler::addConstraint(newcon);
  consd_.push_back(new RecipCons(newcon, ivar, ovar));
}

bool RecipHandler::recipRange_(double l, double u, double &lo, double &hi) const
{
  lo = -INFINITY;
  hi = INFINITY;
  if (l >= 0.0 && u <= 0.0) {
    return false;
  }
  if (l >= 0.0) {            // t > 0
    lo = (u < UBd_) ? 1.0 / u : 0.0;
    hi = (l > LBd_) ? 1.0 / l : INFINITY;
  } else if (u <= 0.0) {     // t < 0
    lo = (u < -LBd_) ? 1.0 / u : -INFINITY;
    hi = (l > -UBd_) ? 1.0 / l : 0.0;
  }
  return true;
}


// Tangent at x0: y + x/x0^2 >= 2/x0 if x0 > 0 (convex side),
//                y + x/x0^2 <= 2/x0 if x0 < 0 (concave side).
ConstraintPtr RecipHandler::addTangent_(VariablePtr x, VariablePtr y,
                                        double x0, RelaxationPtr rel,
                                        ConstraintPtr row)
{
  double lb = -INFINITY, ub = INFINITY;
  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(y, 1.0);
  if (x0 != 0.0) {
    lf->addTerm(x, 1.0 / (x0 * x0));
    (x0 > 0.0 ? lb : ub) = 2.0 / x0;
  }
  if (row) {
    rel->changeConstraint(row, lf, lb, ub);
    return row;
  }
  return rel->newConstraint((FunctionPtr) new Function(lf), lb, ub);
}

void RecipHandler::addLin_(RecipCons &cd, RelaxationPtr rel)
{
  double a = cd.riv->getLb(), b = cd.riv->getUb();
  int s = (a >= 0.0) ? 1 : (b <= 0.0) ? -1 : 0;
  double p[3] = {1.0, 1.0, 1.0};   // tangent points, as |x|

  // x > 0: y >= tangent; x < 0: y <= tangent. If x straddles 0 no
  // tangent is valid and the rows stay free.
  bool use = (s != 0);

  if (use) {
    double lo = std::min(std::max(s > 0 ? a : -b, tMin_), tMax_);
    double hi = std::min(std::max(s > 0 ? b : -a, lo), tMax_);
    double pad = 0.05 * (hi - lo);
    p[0] = lo;
    p[1] = hi;
    // tangents at lo and hi meet at the harmonic mean, kept 5% inside
    p[2] = std::min(std::max(2.0 * lo * hi / (lo + hi), lo + pad), hi - pad);
  }
  for (int i = 0; i < 3; ++i) {
    cd.linCons[i] = addTangent_(cd.riv, cd.rov, use ? s * p[i] : 0.0, rel,
                                cd.linCons[i]);
  }
}

void RecipHandler::addSecant_(RecipCons &cd, RelaxationPtr rel)
{
  double rlb = cd.riv->getLb(), rub = cd.riv->getUb();
  double a = rlb, b = rub;
  double m = 0.0, lb = -INFINITY, ub = INFINITY;
  bool pos = (a >= LBd_), neg = (b <= -LBd_);

  // y = 1/x is convex for x > 0 (chord overestimates), concave for x < 0 (chord underestimates)
  if (pos || neg) {
    double c;
    if (std::fabs(pos ? b : a) < UBd_) {   // y = (a + b - x)/(ab)
      m = -1.0 / (a * b);
      c = (a + b) / (a * b);
    } else {                               // unbounded end: flat row
      c = 1.0 / (pos ? a : b);
    }
    (pos ? ub : lb) = c;
  }

  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (m != 0.0) {
    lf->addTerm(cd.riv, -m);
  }
  if (cd.secCon) {
    rel->changeConstraint(cd.secCon, lf, lb, ub);
  } else {
    cd.secCon = rel->newConstraint((FunctionPtr) new Function(lf), lb, ub);
  }
}

bool RecipHandler::relaxRecip_(RecipCons &cd, RelaxationPtr rel, bool init)
{
  if (init) {
    cd.riv = rel->getVariable(cd.iv->getIndex());
    cd.rov = rel->getVariable(cd.ov->getIndex());
    cd.lastLb = cd.lastUb = NAN;
  }
  double a = cd.riv->getLb(), b = cd.riv->getUb();

  // x confined to the pole neighbourhood: no feasible point
  if (a >= -LBd_ && b <= LBd_) {
    return true;
  }
  // rows already written for these bounds (also the only place this is
  // checked, so addSecant_ always sees fresh bounds)
  if (a == cd.lastLb && b == cd.lastUb) {
    return false;
  }
  cd.lastLb = a;
  cd.lastUb = b;

  addSecant_(cd, rel);
  addLin_(cd, rel);
  return false;
}

void RecipHandler::relaxInitInc(RelaxationPtr rel, SolutionPool *,
                                bool *is_inf)
{ 
  double stime = timer_->query();
  *is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (relaxRecip_(**it, rel, true)) {
      *is_inf = true;
      break;
    }
  }
  relTime_ += timer_->query() - stime;
}

void RecipHandler::relaxNodeInc(NodePtr, RelaxationPtr rel, bool *is_inf)
{ 
  double stime = timer_->query();
  *is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (relaxRecip_(**it, rel, false)) {
      *is_inf = true;
      break;
    }
  }
  relTime_ += timer_->query() - stime;
}

double RecipHandler::getViol_(const RecipCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];
  double xlb = cd.riv->getLb();
  double xub = cd.riv->getUb();

  // x fixed away from the pole: relaxation is exact, nothing to branch on
  if (xub - xlb < vTol_ && std::fabs(xlb) >= LBd_) {
    return 0.0;
  }
  // at the pole: maximal violation; getBrPoint_ guarantees this shrinks
  if (std::fabs(xval) < LBd_) {
    return 1e6;
  }

  double fval = 1.0 / xval;
  double absViol = std::fabs(fhat - fval);
  double relViol = absViol;

  if (std::fabs(fval) + absViol > 1.0) {
    relViol = absViol / (std::fabs(fval) + absViol);
  }
  return relViol;
}

bool RecipHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                              bool &should_prune, double &inf_meas)
{
  return isFeasible_(sol, rel, should_prune, inf_meas);
}

bool RecipHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr, bool &,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + p_->getNumVars());
  bool isfeas = true;
  inf_meas = 0.0;

  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > eTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Recip constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}

void RecipHandler::addCut_(VariablePtr x, VariablePtr y, double xval,
                           double yval, RelaxationPtr rel, bool &ifcuts)
{
  double f = 1.0 / xval;
  // d > 0: y is on the side of 1/x that the tangent at xval cuts off
  double d = (xval > 0.0) ? f - yval : yval - f;

  ifcuts = (d > eTol_ * std::max(1.0, std::fabs(f)));
  if (ifcuts) {
    addTangent_(x, y, xval, rel, 0);
  }
}

void RecipHandler::separate(ConstSolutionPtr sol, NodePtr, RelaxationPtr rel,
                            CutManager *, SolutionPoolPtr, ModVector &,
                            ModVector &, bool *sol_found, SeparationStatus *)
{
  const double *x = sol->getPrimal();
  ++sStats_.iters;
  *sol_found = false;

  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    RecipCons *cd = *it;
    VariablePtr x_var = rel->getRelaxationVar(cd->iv);
    VariablePtr y_var = rel->getRelaxationVar(cd->ov);
    double xval = x[x_var->getIndex()];
    double yval = x[y_var->getIndex()];
    bool added = false;

    // near the pole the tangent is badly scaled: leave it to branching
    if (std::fabs(xval) < tMin_) {
      continue;
    }
    // The tangent at xval is valid only if the whole node domain lies on
    // xval's side of the pole.
    if (xval > 0.0 ? x_var->getLb() < 0.0 : x_var->getUb() > 0.0) {
      continue;
    }
    addCut_(x_var, y_var, xval, yval, rel, added);
    if (added) {
      ++sStats_.tangentcuts;
    }
  }
}

void RecipHandler::getBranchingCandidates(RelaxationPtr, const DoubleVector &x,
                                          ModVector &, BrVarCandSet &cands,
                                          BrCandVector &, bool &is_inf)
{
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  is_inf = false;
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double curviol = getViol_(**it, x);
    if (curviol > eTol_) {
      ConstVariablePtr v = (*it)->riv;
      curc_it = allCands.find(v);
      if (curc_it == allCands.end()) {
        allCands[v] = curviol;
      } else {
        curc_it->second += curviol;
      }
    }
  }

  for (curc_it = allCands.begin(); curc_it != allCands.end(); ++curc_it) {
    BrVarCandPtr br_can = (BrVarCandPtr) new BrVarCand(
        curc_it->first, curc_it->first->getIndex(), curc_it->second,
        curc_it->second);
    cands.insert(br_can);
  }
}

// x straddles 0: branch at 0. x touches 0: branch at +-lbd, so that the
// child inside the pole neighbourhood is pruned in relaxRecip_ and the other
// one is pole-free. Otherwise: LP value pushed 10% inside the bounds.
double RecipHandler::getBrPoint_(VariablePtr v, double xval) const
{
  double lb = v->getLb(), ub = v->getUb();

  if (lb < -LBd_ && ub > LBd_) {
    return 0.0;
  }
  if (lb >= -LBd_ && lb < LBd_) {
    return LBd_;
  }
  if (ub > -LBd_ && ub <= LBd_) {
    return -LBd_;
  }
  lb = std::max(lb, -tMax_);   // cap unbounded domains
  ub = std::min(ub, tMax_);
  double margin = 0.1 * (ub - lb);
  return std::min(std::max(xval, lb + margin), ub - margin);
}

ModificationPtr RecipHandler::getBrMod(BrCandPtr cand, DoubleVector &x,
                                       RelaxationPtr, BranchDirection brdir)
{
  LinModsPtr lmods = (LinModsPtr) new LinMods();
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();
  double value = getBrPoint_(v, x[v->getIndex()]);

  VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(
      v, (brdir == DownBranch) ? Upper : Lower, value);
  lmods->insert(bmod);
  return lmods;
}

Branches RecipHandler::getBranches(BrCandPtr cand, DoubleVector &x,
                                   RelaxationPtr rel, SolutionPoolPtr)
{
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();   // relaxation variable
  VariablePtr v2 = 0;                // original variable
  double value = getBrPoint_(v, x[v->getIndex()]);
  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();

  // Down branch
  BranchPtr branch = (BranchPtr) new Branch();
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  // Up branch
  branch = (BranchPtr) new Branch();
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, value);
    branch->addPMod(mod);
  }
  if (modRel_) {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    branch->addRMod(mod);
  }
  branch->setActivity(value);
  branches->push_back(branch);

  vcand->setNumBranches(2);
#if SPEW
  log_->msgStream(LogDebug1) << me_ << "branching on " << v->getName()
                             << " <= " << value << " or >= " << value
                             << std::endl;
#endif
  return branches;
}

bool RecipHandler::propRecipBnds_(RecipConsPtr cd, bool *changed)
{
  double lo, hi;

  // x -> y
  if (!recipRange_(cd->iv->getLb(), cd->iv->getUb(), lo, hi)) {
    return true;
  }
  if (updatePBnds_((VariablePtr) cd->ov, lo, hi, changed) < 0) {
    return true;
  }
  // y -> x (y bounds re-read: they may just have been tightened)
  if (!recipRange_(cd->ov->getLb(), cd->ov->getUb(), lo, hi)) {
    return true;
  }
  if (updatePBnds_((VariablePtr) cd->iv, lo, hi, changed) < 0) {
    return true;
  }
  return false;
}

int RecipHandler::updatePBnds_(VariablePtr p, double newlb, double newub,
                               bool *changed)
{
  double lb, ub;

  if (p->getType() == Binary || p->getType() == ImplBin ||
      p->getType() == Integer || p->getType() == ImplInt) {
    newlb = std::ceil(newlb - eTol_);
    newub = std::floor(newub + eTol_);
  }

  lb = std::max(p->getLb(), newlb);
  ub = std::min(p->getUb(), newub);
  if (lb > ub + eTol_) {
    return -1;
  }
  if (ub - lb <= vTol_) {   // treat nearly equal bounds as fixed
    lb = ub = 0.5 * (lb + ub);
  }

  if (lb != p->getLb() || ub != p->getUb()) {
    p->setLb_(lb);
    p->setUb_(ub);
    *changed = true;
    ++pStats_.vBnd;
  }
  return 0;
}

bool RecipHandler::varBndsFromCons_(bool *changed)
{
  for (RecipConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    if (propRecipBnds_(*it, changed)) {
      return true;
    }
  }
  return false;
}

SolveStatus RecipHandler::presolve(PreModQ *, bool *changed, Solution **)
{
  ++pStats_.iters;
  *changed = false;
  if (varBndsFromCons_(changed)) {
    return SolvedInfeasible;
  }
  return Finished;
}

bool RecipHandler::presolveNode(RelaxationPtr, NodePtr, SolutionPoolPtr,
                                ModVector &, ModVector &)
{
  return false;
}

std::string RecipHandler::getName() const
{
  return "RecipHandler (Handling 1/x terms).";
}

void RecipHandler::writeStats(std::ostream &out) const
{
  std::streamsize p = out.precision(6);
  out << me_ << "Presolve: iterations           = " << pStats_.iters << std::endl
      << me_ << "Presolve: bounds tightened     = " << pStats_.vBnd << std::endl
      << me_ << "Number of 1/x constraints      = " << consd_.size() << std::endl
      << me_ << "Time in relaxation             = " << relTime_ << std::endl
      << me_ << "Calls to separate              = " << sStats_.iters << std::endl
      << me_ << "Tangent cuts added             = " << sStats_.tangentcuts
      << std::endl;
  out.precision(p);
}
