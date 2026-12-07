//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file ExpHandler.cpp
 * \brief Implement the handler for functions of type
 * y=e^x.
 * \author Neeraj Kumar, IIT Bombay
 */


#include <cmath>
#include <iostream>
#include "MinotaurConfig.h"
#include "Branch.h"
#include "BrVarCand.h"
#include "Constraint.h"
#include "Environment.h"
#include "ExpHandler.h"
#include "Function.h"
#include "LinMods.h"
#include "Logger.h"
#include "Node.h"
#include "QuadraticFunction.h"
#include "Relaxation.h"
#include "SolutionPool.h"
#include "Variable.h"

using namespace Minotaur;

const std::string ExpHandler::me_ = "ExpHandler: ";
ExpHandler::ExpHandler(EnvPtr env, ProblemPtr problem)
  : bStats_(),
    pStats_(),
    sStats_(),
    LBd_(-1e6),
    UBd_(700),
    bTol_(1e-6),
    env_(env),
    orig_(problem),
    optCuts_(),
    aTol_(1e-6),
    rTol_(1e-6),
    eTol_(1e-8),
    vTol_(1e-6),
    p_(problem),
    log_(env->getLogger()),
    timer_(0),
    relTime_(0.0),
    tmpX_(),
    grad_()
{
  tmpX_.assign(problem->getNumVars(), 0.0);
  grad_.assign(problem->getNumVars(), 0.0);
}
ExpHandler::~ExpHandler()
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    delete *it;
  }
}

// replaces initRelax_ and updateRelax_
void ExpHandler::relaxExp_(ExpCons &cd, RelaxationPtr rel, bool init)
{
  if (init) {
    cd.riv = rel->getRelaxationVar(cd.iv);
    cd.rov = rel->getRelaxationVar(cd.ov);
    cd.secCon = 0;
    cd.linCons.clear();
    cd.lastLb = cd.lastUb = NAN;
  }
  addSecant_(cd, rel);               // created at root, overwritten at later nodes
  if (init) {
    addLin_(cd, rel);                // tangents once at root; more via separate()
  }
}

void ExpHandler::relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf)
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    relaxExp_(**it, rel, true);
  }
  *is_inf = false;
}

void ExpHandler::relaxNodeInc(NodePtr , RelaxationPtr rel, bool *is_infeasible)
{
  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    relaxExp_(**it, rel, false);
  }
  *is_infeasible = false;
}



void ExpHandler::addSecant_(ExpCons &cd, RelaxationPtr rel)
{
  double rlb = cd.riv->getLb(), rub = cd.riv->getUb();

  if (cd.secCon &&
      (rlb == cd.lastLb || (rlb > cd.lastLb && rlb - cd.lastLb <= bTol_)) &&
      (rub == cd.lastUb || (rub < cd.lastUb && cd.lastUb - rub <= bTol_))) {
    return;
  }
  cd.lastLb = rlb;
  cd.lastUb = rub;

  // free row if x is unbounded or outside the domain guards
  double m = 0.0, ub = INFINITY;
  if (rlb >= LBd_ && rub <= UBd_) {
    if (rub - rlb > 1e-6) {
      m  = (std::exp(rub) - std::exp(rlb)) / (rub - rlb);
      ub = std::exp(rlb) - m * rlb;
    } else {
      ub = std::exp(rub);            // nearly fixed: flat row at the upper value
    }
  }

  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(cd.rov, 1.0);
  if (m != 0.0) lf->addTerm(cd.riv, -m);

  if (cd.secCon) {
    rel->changeConstraint(cd.secCon, lf, -INFINITY, ub);
  } else {
    cd.secCon = rel->newConstraint((FunctionPtr) new Function(lf), -INFINITY, ub);
  }
}

ConstraintPtr ExpHandler::addTangent_(VariablePtr x, VariablePtr y, double x0,
                                      RelaxationPtr rel)
{
  double d = std::exp(x0);
  LinearFunctionPtr lf = (LinearFunctionPtr) new LinearFunction();
  lf->addTerm(y, 1.0);
  lf->addTerm(x, -d);
  return rel->newConstraint((FunctionPtr) new Function(lf), d * (1.0 - x0), INFINITY);
}


void ExpHandler::addLin_(ExpCons &cd, RelaxationPtr rel)
{
  double a = std::max(cd.riv->getLb(), LBd_);
  double b = std::min(cd.riv->getUb(), UBd_);
  double pts[3] = {a, b, 0.5 * (a + b)};
  int n = 1;                         // fixed variable: one tangent is enough

  if (b - a > 1e-5) {
    // third point: intersection of tangents at a and b, kept 5% inside
    double d   = b - a;
    double xi  = b - 1.0 + d / std::expm1(d);
    double pad = 0.05 * d;
    pts[2] = std::min(std::max(xi, a + pad), b - pad);
    n = 3;
  }
  for (int i = 0; i < n; ++i) {
    cd.linCons.push_back(addTangent_(cd.riv, cd.rov, pts[i], rel));
  }
}

double ExpHandler::getViol_(const ExpCons &cd, const DoubleVector &x) const
{
  double xval = x[cd.riv->getIndex()];
  double fhat = x[cd.rov->getIndex()];

  if (cd.riv->getUb() - cd.riv->getLb() < vTol_) return 0.0;  // fixed x (was in isFeasible_)
  if (xval > UBd_) return 1e9;                                // exp overflow, like Log's domain case

  double fval = std::exp(xval);
  double absViol = std::fabs(fhat - fval);
  double relViol = absViol;
  if (std::fabs(fval) + absViol > 1.0) {
    relViol = absViol / (std::fabs(fval) + absViol);
  }
  return relViol;
}


void ExpHandler::addConstraint(ConstraintPtr newcon,
                               ConstVariablePtr ivar,
                               ConstVariablePtr ovar,
                               char sense)
{
  Handler::addConstraint(newcon);

  // Drop constness internally to allow bound changes in presolve
  VariablePtr vivar = (VariablePtr) ivar;
  VariablePtr vovar = (VariablePtr) ovar;

  consd_.push_back(new ExpCons(newcon, vivar, vovar, sense));
}


void ExpHandler::addCut_(ExpCons &cd, VariablePtr x, VariablePtr y,
                         double xval, double yval, RelaxationPtr rel,
                         bool &ifcuts)
{
  // Cut only if the LP can see it (gap above LP tolerance, scaled by |y|)
  // and it is not the same point as last time. Otherwise the node re-solves
  // an unchanged LP forever; report "no cut" so the node branches instead.
  double ey  = std::exp(xval);
  double gap = ey - yval;
  ifcuts = (gap > aTol_ * std::max(1.0, std::fabs(ey))) &&
           !(std::fabs(xval - cd.lastCutX) < 1e-9);
  if (ifcuts) {
    addTangent_(x, y, xval, rel);
    cd.lastCutX = xval;
  }
}

bool ExpHandler::isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                            bool &should_prune, double &inf_meas)
{
  return isFeasible_(sol, rel, should_prune, inf_meas);
}


bool ExpHandler::isFeasible_(ConstSolutionPtr sol, RelaxationPtr, bool &,
                             double &inf_meas)
{
  const double *primal = sol->getPrimal();
  DoubleVector x(primal, primal + p_->getNumVars());
  bool isfeas = true;
  inf_meas = 0.0;

  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    double viol = getViol_(**it, x);
    if (viol > eTol_) {
      isfeas = false;
      inf_meas += viol;
#if SPEW
      log_->msgStream(LogDebug1) << me_ << "Exp constraint violated: ";
      (*it)->con->write(log_->msgStream(LogDebug1));
      log_->msgStream(LogDebug1) << " | Violation = " << viol << std::endl;
#endif
    }
  }
  return isfeas;
}


void ExpHandler::separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                          CutManager* cutman, SolutionPoolPtr s_pool,
                          ModVector& p_mods, ModVector& r_mods, bool* sol_found,
                          SeparationStatus* status)
{
  (void)node; (void)cutman; (void)s_pool; (void)p_mods; (void)r_mods;
  
  double xval, yval;
  const double* x = sol->getPrimal();
  bool ifcuts = false;
  ++sStats_.iters;
  *sol_found = false;
  
  for(ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    ExpCons* cd = *it;
    
    // Get current relaxation variables
    VariablePtr x_var = rel->getRelaxationVar(cd->iv);
    VariablePtr y_var = rel->getRelaxationVar(cd->ov);
    
    xval = x[x_var->getIndex()];
    yval = x[y_var->getIndex()];

    if (xval > UBd_) continue; 

    bool added = false;
    addCut_(*cd, x_var, y_var, xval, yval, rel, added);

#if SPEW
    if (added) {
      log_->msgStream(LogDebug1) << me_ << "tangent added at x = " << xval
                                 << " e^x = " << exp(xval) << " y = " << yval
                                 << " gap = " << exp(xval) - yval << std::endl;
    }
#endif

       if (added) {
      ifcuts = true;
       ++sStats_.tangentcuts;
    }
  }

  if (ifcuts) {
    *status = SepaResolve;
  }
}
void ExpHandler::getBranchingCandidates(RelaxationPtr,
                                        const DoubleVector &x,
                                        ModVector &,
                                        BrVarCandSet &cands,
                                        BrCandVector &,
                                        bool &is_inf)
{
  is_inf = false;
  std::map<ConstVariablePtr, double> allCands;
  std::map<ConstVariablePtr, double>::iterator curc_it;

  for (ExpConsIter it = consd_.begin(); it != consd_.end(); ++it) {
    ExpCons &cd = **it;
    double curviol = getViol_(cd, x);
    if (curviol > eTol_) {


#if SPEW
      log_->msgStream(LogDebug1) 
          << "branching candidate for e^x: " << cd.iv->getName()
          << " value = " << x[cd.riv->getIndex()] 
          << " aux var: " << cd.ov->getName()
          << " value = " << x[cd.rov->getIndex()] 
          << " violation = " << curviol << std::endl;
#endif

      ConstVariablePtr v = cd.riv;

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
      curc_it->first,
      curc_it->first->getIndex(),
      curc_it->second,
      curc_it->second);
    cands.insert(br_can);
  }
}

ModificationPtr ExpHandler::getBrMod(BrCandPtr cand,
                                     DoubleVector &x,
                                     RelaxationPtr,
                                     BranchDirection brdir)
{
  LinModsPtr lmods = (LinModsPtr) new LinMods();

  double minFromBds = 0.1;
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar();

  double xval = x[v->getIndex()];
  double value = xval;
double lb  = std::max(v->getLb(), LBd_);
double ub  = std::min(v->getUb(), UBd_);
double len = ub - lb;
    if (value < lb + minFromBds * len) {
  value = lb + minFromBds * len;
} else if (value > ub - minFromBds * len) {
  value = ub - minFromBds * len;
}
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    std::cerr <<me_<< "Warning!  Branching on variable with bounds/value: ["
              << v->getLb() << " , " << value << "  " << v->getUb() << " ]"
              << std::endl;
  }

  if (brdir == DownBranch) {
    VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    lmods->insert(bmod);
    //add linearization correspoding to new bound
  } else if (brdir == UpBranch) {
    VarBoundModPtr bmod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    lmods->insert(bmod);
    //add linearization correspoding to new bound
  }

  return lmods;
}

Branches ExpHandler::getBranches(BrCandPtr cand,
                                 DoubleVector &x,
                                 RelaxationPtr rel,
                                 SolutionPoolPtr)
{
 double minFromBds = 0.1;
  BrVarCandPtr vcand = dynamic_cast<BrVarCand *>(cand);
  VariablePtr v = vcand->getVar(); // Relaxation variable
  VariablePtr v2 = 0;              // Original variable
  double xval = x[v->getIndex()];
  double value = xval;
 double lb  = std::max(v->getLb(), LBd_);
double ub  = std::min(v->getUb(), UBd_);
double len = ub - lb;  VarBoundModPtr mod;
  Branches branches = (Branches) new BranchPtrVector();
if (value < lb + minFromBds * len) {
  value = lb + minFromBds * len;
} else if (value > ub - minFromBds * len) {
  value = ub - minFromBds * len;
}
  if (!(value > v->getLb() + 1e-8 && value < v->getUb() - 1e-8)) {
    std::cerr << "Warning!  Branching on variable with bounds/value: ["
              << v->getLb() << " , " << value << "  " << v->getUb() << " ]"
              << std::endl;
  }

 
    // Down Branch
 
  BranchPtr branch = (BranchPtr) new Branch();
 
  // Problem Modification 
  if (modProb_) {
    v2 = rel->getOriginalVar(v);
    mod = (VarBoundModPtr) new VarBoundMod(v2, Upper, value);
    branch->addPMod(mod);
  }
  
  if(modRel_) 
  {
    mod = (VarBoundModPtr) new VarBoundMod(v, Upper, value);
    branch->addRMod(mod);
  }
  
  branch->setActivity(value);
  branches->push_back(branch);

    // Up Branch
   branch = (BranchPtr) new Branch();
  
  // Problem Modification
  if (modProb_) {
    mod = (VarBoundModPtr) new VarBoundMod(v2, Lower, value);
    branch->addPMod(mod);
  }
  
  if(modRel_)
  {
    mod = (VarBoundModPtr) new VarBoundMod(v, Lower, value);
    branch->addRMod(mod);
  }
  
  branch->setActivity(value);
  branches->push_back(branch);
  vcand->setNumBranches(2);
 #if SPEW
  log_->msgStream(LogDebug1)
      << me_ << "branching on " << v->getName() << " <= " << value << " or "
      << " >= " << value << std::endl;
#endif

  return branches;
}





double ExpHandler::addDefaultExpBounds_(VariablePtr x, BoundType lu)
{
  if (lu == Lower) {
    if (x->getLb() > -INFINITY) return x->getLb();     // given: keep
    ++bStats_.dlb;
    return std::min(LBd_, x->getUb());
  }
  if (x->getUb() < INFINITY) return x->getUb();
  ++bStats_.dub;
  return std::max(UBd_, x->getLb());
}

bool ExpHandler::propExpBnds_(ExpConsPtr cdata, bool *changed)
{
  VariablePtr x = cdata->iv;  // input variable x
  VariablePtr y = cdata->ov;  // output variable y = e^x

  double xlb = x->getLb();
  double xub = x->getUb();
  double ylb = y->getLb();
  double yub = y->getUb();

  double new_ylb, new_yub, new_xlb, new_xub;

  //  Infeasibility Check ---
  if (yub <= 0.0) {
    return true; 
  }

  //  Forward propagation: x -> y 
  
  new_ylb = (xlb > LBd_) ? std::exp(xlb) : 0.0;
  new_yub = (xub < UBd_) ? std::exp(xub) : INFINITY;

  if (updatePBnds_(y, new_ylb, new_yub, changed) < 0) {
    return true;
  }

  // Backward propagation: y -> x 
  // inverse of e^x is ln(y)
   new_xlb = (ylb > 0.0) ? std::log(ylb) : -INFINITY;
   new_xub = (yub < 1e300) ? std::log(yub) : INFINITY;

  if (updatePBnds_(x, new_xlb, new_xub, changed) < 0) {
    return true;
  }

  // default bounds on x only where y's bounds gave no finite one
  if (updatePBnds_(x, addDefaultExpBounds_(x, Lower),
                   addDefaultExpBounds_(x, Upper), changed) < 0) {
    return true;
  }

  return false;
}

int ExpHandler::updatePBnds_(VariablePtr p,
                             double newlb,
                             double newub,
                             bool *changed)
{
  double oldlb = p->getLb();
  double oldub = p->getUb();
  double lb = oldlb;
  double ub = oldub;
  bool tight = false;

  if (newlb > p->getLb() + bTol_ || newub < p->getUb() - bTol_) {
  log_->msgStream(LogDebug2) << me_ <<" Tightening bounds for: " << p->getName() 
              << " (Index: " << p->getIndex() << ")" << std::endl;
  }

  if (p->getType() == Binary || p->getType() == ImplBin ||
      p->getType() == Integer || p->getType() == ImplInt) {

// it checks if that number is extremely close (within 0.0001) to a whole number or not
   if (std::abs(newlb - std::round(newlb)) < 1e-4) {
    newlb = std::round(newlb);
  }
  if (std::abs(newub - std::round(newub)) < 1e-4) {
    newub = std::round(newub);
  }
  
    // Lower bound: ceil only if newlb is significantly greater,
    // else floor 
    if (newlb - floor(newlb)  < eTol_) {
      newlb = floor(newlb);
    } else {
      newlb = ceil(newlb);
    }

    //  Upper bound: floor only if newub is siginficantly smaller
    // else ceil 

    if (ceil(newub) - newub < eTol_) {
      newub = ceil(newub);
    } else {
      newub = floor(newub);
    }
  }

  // Tighten lower bound if possible
  if (newlb > lb + bTol_) {
    lb = newlb;
    tight = true;
    *changed = true;
    ++pStats_.vBnd;
  }

  // Tighten upper bound if possible
  if (newub < ub - bTol_) {
    ub = newub;
    tight = true;
    *changed = true;
    ++pStats_.vBnd;
  }


 // Infeasibility check
  if (lb > ub + eTol_ ) {
    log_->msgStream(LogDebug2) << me_
      << "Infeasible bounds for variable " << p->getName()
      << ": [" << lb << ", " << ub << "]" << std::endl;
    return -1;
  }
 
   //Treat nearly-equal boundS
  if (fabs(ub - lb) <= vTol_) {
    double mid = 0.5 * (lb + ub);
    lb = mid;
    ub = mid;
  }
 
   // Apply changes
  if (tight) {
    p->setLb_(lb);
    p->setUb_(ub);
  }

  return 0;
}








bool ExpHandler::varBndsFromCons_(bool *changed)
{
  bool is_inf = false;

  for (std::vector<ExpConsPtr>::const_iterator it = consd_.begin();
       it != consd_.end(); ++it) {
    is_inf = propExpBnds_(*it, changed);
    if (is_inf) {
      return true;
    }
  }

  return false;
}

SolveStatus ExpHandler::presolve(PreModQ *,
                                 bool *changed,
                                 Solution **)
{
  bool is_inf = false;
  SolveStatus status = Started;
  ++pStats_.iters;
  *changed = false;

  if (!consd_.empty()) {
    is_inf = varBndsFromCons_(changed);
    if (is_inf) {
      status = SolvedInfeasible;
      return status;
    }
  }

    if (status == Started) {
    status = Finished;
  }

  return status;
}

bool ExpHandler::presolveNode(RelaxationPtr,
                              NodePtr,
                              SolutionPoolPtr,
                              ModVector &,
                              ModVector &)
{
  return false;
}



std::string ExpHandler::getName() const
{
  return "ExpHandler (Handling e^x terms).";
}

void ExpHandler::writeStats(std::ostream &out) const
{   
  std::streamsize p = out.precision(6);

  out << me_ << "Statistics for presolve by ExpHandler:" << std::endl
      << me_ << "Number of iterations            = " << pStats_.iters << std::endl
      << me_ << "Number of exp constraints       = " << consd_.size() << std::endl
      << me_ << "Times variables tightened       = " << pStats_.vBnd << std::endl
      << me_ << "Time taken in presolve          = " << pStats_.time << std::endl;

  out << me_ << "Statistics for relaxation by ExpHandler:" << std::endl
      << me_ << "Time taken in relaxation        = " << relTime_ << std::endl
      << me_ << "Constraints with default lb     = " << bStats_.dlb << std::endl
      << me_ << "Constraints with default ub     = " << bStats_.dub << std::endl;

  out << me_ << "Statistics for separation by ExpHandler:" << std::endl
      << me_ << "Number of calls to separate     = " << sStats_.iters << std::endl
      << me_ << "Number of tangent cuts added    = " << sStats_.tangentcuts << std::endl
      << me_ << "Time taken in separation        = " << sStats_.time << std::endl;
  out.precision(p);
}
