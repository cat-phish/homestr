import { render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { beforeEach, describe, expect, it, vi } from 'vitest';

import { api, ApiError, clearToken } from '@/api/client';
import { RegisterForm } from '@/components/RegisterForm';

const member = { id: 'u2', name: 'Grace', email: 'grace@example.com', role: 'user' as const };

async function fillForm(password = 'member-password', confirmation = password): Promise<void> {
  await userEvent.type(screen.getByLabelText('Name'), 'Grace');
  await userEvent.type(screen.getByLabelText('Email'), 'grace@example.com');
  await userEvent.type(screen.getByLabelText('Password'), password);
  await userEvent.type(screen.getByLabelText('Confirm password'), confirmation);
}

beforeEach(() => {
  vi.restoreAllMocks();
  clearToken();
});

describe('RegisterForm', () => {
  it('registers and hands the new user to the caller', async () => {
    const register = vi.spyOn(api, 'register').mockResolvedValue({ token: 't', user: member });
    const onAuthenticated = vi.fn();
    render(<RegisterForm onAuthenticated={onAuthenticated} onShowLogin={vi.fn()} />);

    await fillForm();
    await userEvent.click(screen.getByRole('button', { name: 'Create account' }));

    expect(register).toHaveBeenCalledWith('Grace', 'grace@example.com', 'member-password');
    expect(onAuthenticated).toHaveBeenCalledWith(member);
  });

  it('does not call the hub when the passwords differ', async () => {
    const register = vi.spyOn(api, 'register');
    render(<RegisterForm onAuthenticated={vi.fn()} onShowLogin={vi.fn()} />);

    await fillForm('member-password', 'another-password');
    await userEvent.click(screen.getByRole('button', { name: 'Create account' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('The passwords do not match');
    expect(register).not.toHaveBeenCalled();
  });

  it('shows the hub message when the email is already registered', async () => {
    vi.spyOn(api, 'register').mockRejectedValue(
      new ApiError(409, 'an account with this email already exists'),
    );
    const onAuthenticated = vi.fn();
    render(<RegisterForm onAuthenticated={onAuthenticated} onShowLogin={vi.fn()} />);

    await fillForm();
    await userEvent.click(screen.getByRole('button', { name: 'Create account' }));

    expect(await screen.findByRole('alert')).toHaveTextContent(
      'an account with this email already exists',
    );
    expect(onAuthenticated).not.toHaveBeenCalled();
  });

  it('reports an unreachable hub', async () => {
    vi.spyOn(api, 'register').mockRejectedValue(new Error('offline'));
    render(<RegisterForm onAuthenticated={vi.fn()} onShowLogin={vi.fn()} />);

    await fillForm();
    await userEvent.click(screen.getByRole('button', { name: 'Create account' }));

    expect(await screen.findByRole('alert')).toHaveTextContent('Could not reach the hub');
  });

  it('returns to sign-in on request', async () => {
    const onShowLogin = vi.fn();
    render(<RegisterForm onAuthenticated={vi.fn()} onShowLogin={onShowLogin} />);

    await userEvent.click(screen.getByRole('button', { name: 'Back to sign in' }));

    expect(onShowLogin).toHaveBeenCalledOnce();
  });
});
