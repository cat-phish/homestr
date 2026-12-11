import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { api, ApiError, clearToken } from '@/api/client';
import { ProfilePage } from '@/components/ProfilePage';
import type { User } from '@/types';

const member: User = { id: 'u2', name: 'Grace', email: 'grace@example.com', role: 'user' };
const admin: User = { id: 'u1', name: 'Ada', email: 'admin@homestr.local', role: 'admin' };

beforeEach(() => {
  vi.restoreAllMocks();
  clearToken();
});

describe('details', () => {
  it('saves a new name without asking for a password', async () => {
    const updated = { ...member, name: 'Grace Hopper' };
    const update = vi.spyOn(api, 'updateProfile').mockResolvedValue(updated);
    const onUserChange = vi.fn();
    render(<ProfilePage user={member} onUserChange={onUserChange} />);

    expect(screen.queryByLabelText(/Current password \(needed/)).not.toBeInTheDocument();
    await userEvent.clear(screen.getByLabelText('Name'));
    await userEvent.type(screen.getByLabelText('Name'), 'Grace Hopper');
    await userEvent.click(screen.getByRole('button', { name: 'Save details' }));

    expect(update).toHaveBeenCalledWith({ name: 'Grace Hopper' });
    expect(onUserChange).toHaveBeenCalledWith(updated);
    expect(await screen.findByRole('status')).toHaveTextContent('Profile saved');
  });

  it('asks for the current password when the email changes and sends both', async () => {
    const updated = { ...member, email: 'new@example.com' };
    const update = vi.spyOn(api, 'updateProfile').mockResolvedValue(updated);
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await userEvent.clear(screen.getByLabelText('Email'));
    await userEvent.type(screen.getByLabelText('Email'), 'new@example.com');
    await userEvent.type(
      screen.getByLabelText('Current password (needed to change email)'),
      'member-password',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Save details' }));

    expect(update).toHaveBeenCalledWith({
      name: 'Grace',
      email: 'new@example.com',
      currentPassword: 'member-password',
    });
  });

  it('shows the hub message when the email is taken', async () => {
    vi.spyOn(api, 'updateProfile').mockRejectedValue(
      new ApiError(409, 'an account with this email already exists'),
    );
    const onUserChange = vi.fn();
    render(<ProfilePage user={member} onUserChange={onUserChange} />);

    await userEvent.clear(screen.getByLabelText('Email'));
    await userEvent.type(screen.getByLabelText('Email'), 'taken@example.com');
    await userEvent.type(
      screen.getByLabelText('Current password (needed to change email)'),
      'member-password',
    );
    await userEvent.click(screen.getByRole('button', { name: 'Save details' }));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'an account with this email already exists',
    );
    expect(onUserChange).not.toHaveBeenCalled();
  });

  it('locks the administrator email', () => {
    render(<ProfilePage user={admin} onUserChange={vi.fn()} />);

    expect(screen.getByLabelText('Email')).toBeDisabled();
    expect(screen.getByText('The administrator email cannot be changed.')).toBeInTheDocument();
  });
});

describe('password', () => {
  async function fill(current: string, next: string, confirmation: string): Promise<void> {
    await userEvent.type(screen.getByLabelText('Current password'), current);
    await userEvent.type(screen.getByLabelText('New password'), next);
    await userEvent.type(screen.getByLabelText('Confirm new password'), confirmation);
  }

  it('does not call the hub when the new passwords differ', async () => {
    const update = vi.spyOn(api, 'updateProfile');
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await fill('member-password', 'replacement-1', 'replacement-2');
    await userEvent.click(screen.getByRole('button', { name: 'Change password' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('The new passwords do not match');
    expect(update).not.toHaveBeenCalled();
  });

  it('changes the password and clears the fields', async () => {
    const update = vi.spyOn(api, 'updateProfile').mockResolvedValue(member);
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await fill('member-password', 'replacement-1', 'replacement-1');
    await userEvent.click(screen.getByRole('button', { name: 'Change password' }));

    expect(update).toHaveBeenCalledWith({
      newPassword: 'replacement-1',
      currentPassword: 'member-password',
    });
    expect(await screen.findByRole('status')).toHaveTextContent('Password changed');
    expect(screen.getByLabelText('New password')).toHaveValue('');
  });

  it('reports a wrong current password', async () => {
    vi.spyOn(api, 'updateProfile').mockRejectedValue(
      new ApiError(403, 'the current password is incorrect'),
    );
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await fill('wrong-password', 'replacement-1', 'replacement-1');
    await userEvent.click(screen.getByRole('button', { name: 'Change password' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('the current password is incorrect');
  });
});

describe('delete account', () => {
  it('needs a second step and the password before deleting', async () => {
    const remove = vi.spyOn(api, 'deleteAccount').mockResolvedValue();
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    expect(screen.queryByLabelText('Confirm with your password')).not.toBeInTheDocument();
    await userEvent.click(screen.getByRole('button', { name: 'Delete account' }));
    expect(remove).not.toHaveBeenCalled();
    await userEvent.type(screen.getByLabelText('Confirm with your password'), 'member-password');
    await userEvent.click(screen.getByRole('button', { name: 'Permanently delete my account' }));

    expect(remove).toHaveBeenCalledWith('member-password');
  });

  it('keeps the account when the password is wrong', async () => {
    vi.spyOn(api, 'deleteAccount').mockRejectedValue(
      new ApiError(403, 'the password is incorrect'),
    );
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await userEvent.click(screen.getByRole('button', { name: 'Delete account' }));
    await userEvent.type(screen.getByLabelText('Confirm with your password'), 'wrong-password');
    await userEvent.click(screen.getByRole('button', { name: 'Permanently delete my account' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('the password is incorrect');
    expect(screen.getByRole('button', { name: 'Permanently delete my account' })).toBeEnabled();
  });

  it('can be cancelled', async () => {
    render(<ProfilePage user={member} onUserChange={vi.fn()} />);

    await userEvent.click(screen.getByRole('button', { name: 'Delete account' }));
    await userEvent.click(screen.getByRole('button', { name: 'Cancel' }));

    expect(screen.queryByLabelText('Confirm with your password')).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Delete account' })).toBeInTheDocument();
  });

  it('explains that the administrator cannot be deleted', () => {
    render(<ProfilePage user={admin} onUserChange={vi.fn()} />);

    expect(screen.getByText('The administrator account cannot be deleted.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Delete account' })).not.toBeInTheDocument();
  });
});
