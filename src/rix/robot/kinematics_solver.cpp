#include "rix/robot/kinematics_solver.hpp"

#include <Eigen/Geometry>
#include <random>

#include "rix/robot/eigen_util.hpp"

namespace rix {
namespace robot {

double get_random(double lower, double upper) {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<> dist(lower, upper);  // [lower, upper)
    return dist(gen);
}

KinematicsSolver::KinematicsSolver(std::shared_ptr<RobotModel> robot, double step_scale, double tolerance,
                                   uint32_t max_iterations)
    : robot_(robot), step_scale_(step_scale), tolerance_(tolerance), max_iterations_(max_iterations) {}

bool KinematicsSolver::solve_ik(const std::string &link_name, const rix::msg::geometry::Transform &goal,
                                rix::msg::sensor::JS initial_guess, rix::msg::sensor::JS &solution) {
    auto chain = robot_->get_joints_in_chain(link_name);
    if (initial_guess.joint_states.empty()) {
        for (auto j : chain) {
            double p;
            if (j->limits().lower == 0 && j->limits().upper == 0) {
                p = get_random(-M_PI, M_PI);
            } else if (j->limits().lower < -1000 || j->limits().upper > 1000) {
                p = 0;
            } else {
                p = get_random(j->limits().lower, j->limits().upper);
            }

            rix::msg::sensor::JointState joint_state;
            joint_state.name = j->name();
            joint_state.position = p;
            joint_state.velocity = 0;
            joint_state.effort = 0;
            initial_guess.joint_states.push_back(joint_state);
        }
    }

    robot_->set_state(initial_guess);

    // TODO: Implement the Gauss-Newton loop with output as a single solution
    Eigen::Affine3d goal_eigen = rix::robot::msg_to_eigen(goal);

    for (uint32_t iter = 0; iter < max_iterations_; ++iter) {
        if (iterate_ik(chain, link_name, goal_eigen)) {
            solution = robot_->get_joint_states();
            return true;
        }
    }
    solution = robot_->get_joint_states();

    return false;
}

bool KinematicsSolver::solve_ik(const std::string &link_name, const rix::msg::geometry::Transform &goal,
                                rix::msg::sensor::JS initial_guess, std::vector<rix::msg::sensor::JS> &solution) {
    auto chain = robot_->get_joints_in_chain(link_name);
    if (initial_guess.joint_states.empty()) {
        for (auto j : chain) {
            double p;
            if (j->limits().lower == 0 && j->limits().upper == 0) {
                p = get_random(-M_PI, M_PI);
            } else if (j->limits().lower < -1000 || j->limits().upper > 1000) {
                p = 0;
            } else {
                p = get_random(j->limits().lower, j->limits().upper);
            }

            rix::msg::sensor::JointState joint_state;
            joint_state.name = j->name();
            joint_state.position = p;
            joint_state.velocity = 0;
            joint_state.effort = 0;
            initial_guess.joint_states.push_back(joint_state);
        }
    }

    robot_->set_state(initial_guess);

    // TODO: Implement the Gauss-Newton loop with output as a trajectory from initial_guess to solution
    solution.clear();
    solution.push_back(robot_->get_joint_states());

    Eigen::Affine3d goal_eigen = rix::robot::msg_to_eigen(goal);

    for (uint32_t iter = 0; iter < max_iterations_; ++iter) {
        if (iterate_ik(chain, link_name, goal_eigen)) {
            solution.push_back(robot_->get_joint_states());
            return true;
        }
        solution.push_back(robot_->get_joint_states());
    }

    return false;
}

rix::msg::geometry::Transform KinematicsSolver::solve_fk(const std::string &link) const {
    // TODO: Implement forward kinematics
    Eigen::Affine3d transform = Eigen::Affine3d::Identity();

    auto chain = robot_->get_joints_in_chain(link);


    for (auto j : chain) {
        Eigen::Affine3d O_J = rix::robot::msg_to_eigen(j->origin());
        Eigen::Affine3d X = rix::robot::msg_to_eigen(j->transform());

        transform = transform * O_J * X;
    }

    return rix::robot::eigen_to_msg(transform);
}

Eigen::MatrixXd KinematicsSolver::get_jacobian(const std::vector<std::shared_ptr<Joint>> &chain,
                                               Eigen::Affine3d &ee_transform) {
    // TODO: Implement Jacobian calculation (store the current end effector transform into ee_transform for later use)
    uint32_t N = chain.size();
    Eigen::MatrixXd J(6, N);

    std::vector<Eigen::Affine3d> T_joints;
    Eigen::Affine3d transform = Eigen::Affine3d::Identity();

    for (auto j : chain) {
        Eigen::Affine3d O_J = rix::robot::msg_to_eigen(j->origin());
        Eigen::Affine3d X = rix::robot::msg_to_eigen(j->transform());
        transform = transform * O_J * X;
        T_joints.push_back(transform);

    }

    ee_transform = T_joints.back();
    Eigen::Vector3d o_ee = ee_transform.translation();

    for (uint32_t i = 0; i < N; ++i) {
        Eigen::Affine3d T_i = T_joints[i];
        Eigen::Vector3d o_i = T_i.translation();

        Eigen::Vector3d local_axis = rix::robot::msg_to_eigen(chain[i]->axis()).head<3>();
        Eigen::Vector3d z_i = T_i.linear() * local_axis;

        auto type = chain[i]->type();

        if (type == Joint::Type::FIXED) {
            J.col(i).setZero();

        }

        else if (type == Joint::Type::REVOLUTE || type == Joint::Type::CONTINUOUS) {
            J.block<3, 1>(0, i) = z_i.cross(o_ee - o_i);
            J.block<3, 1>(3, i) = z_i;
        }
        else if (type == Joint::Type::PRISMATIC) {
            J.block<3, 1>(0, i) = z_i;
            J.block<3, 1>(3, i).setZero();
        }
    }

    return J;
}

bool KinematicsSolver::iterate_ik(const std::vector<std::shared_ptr<Joint>> &chain, const std::string &link_name,
                                  const Eigen::Affine3d &goal) {
    // TODO: Implement a single iteration of the IK solver using Gauss-Newton
    Eigen::Affine3d ee_transform;
    Eigen::MatrixXd J = get_jacobian(chain, ee_transform);

    Eigen::VectorXd dp(6);

    dp.head<3>() = goal.translation() - ee_transform.translation();

    Eigen::AngleAxisd rotation_error(goal.rotation() * ee_transform.rotation().transpose());
    dp.tail<3>() = rotation_error.axis() * rotation_error.angle();

    double error = dp.norm();
    if (error < tolerance_) {
        return true;
    }

    Eigen::MatrixXd J_inv;
    uint32_t N = chain.size();

    if ( N == 6) {
        J_inv = J.inverse();
    }
    else if (N < 6) {
        Eigen::MatrixXd JT = J.transpose();
        J_inv = (JT * J).inverse() * JT;
    }
    else {
        Eigen::MatrixXd JT = J.transpose();
        J_inv = JT * (J * JT).inverse();

    }

    Eigen::VectorXd dq = J_inv * dp;

    for (uint32_t k = 0; k < chain.size(); ++k) {
        auto j = chain[k];
        double new_pos = j->clamp(j->position() + step_scale_ * dq(k));
        j->set_state(new_pos, 0.0, 0.0);

    }


    return false;
}

}  // namespace robot
}  // namespace rix